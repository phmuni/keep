#pragma once
// The document the editor's Cutscene window works on: a cutscene file (engine/cutscene.h) as JSON. Every edit goes
// through here, in memory until save(). One on its way to being right (an animation with no clip yet) is allowed:
// reading() says what is missing, and where each shot and event is on the timeline all the same. No ImGui, so tests can
// reach it.

#include "engine/cutscene.h"
#include <glm/glm.hpp>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// A field of a shot, an event or the cutscene itself, for the inspector. One left at `initial` is not in the file.
struct CutsceneField {
  enum class Kind { Number, Flag, Text, Entity, Clip, Trigger, Sound, Function, Action, Ease, Vector, Color, Value };
  const char *name;
  const char *label;
  Kind kind;
  nlohmann::json initial; // null: it may be left out, and is then nothing
  bool required = false;  // always written
  float least = 0.0f, most = 0.0f;
  const char *tip = "";
};

class CutsceneDocument {
public:
  using Json = nlohmann::ordered_json; // the fields stay in the order the file has them
  using In = Cutscene::Problem::In;
  struct Selection {
    In in = In::File; // the cutscene itself: nothing is selected
    int index = -1;
    int key = 0; // of a shot
    bool operator==(const Selection &other) const { return in == other.in && index == other.index && key == other.key; }
  };
  struct State {
    Json data;
    Selection selected;
    bool operator==(const State &other) const { return data == other.data; } // what an undo step is about
  };

  // False, with the document open before left as it is, if the file is not a cutscene; `error` says why
  bool open(const std::string &asset, std::string &error);
  void close() { *this = CutsceneDocument(); }
  bool isOpen() const { return !m_asset.empty(); }
  const std::string &asset() const { return m_asset; }
  bool save(std::string &error);
  bool dirty() const { return isOpen() && m_state.data != m_saved; }
  bool changedOnDisk() const; // another program wrote the file since it was read or saved here

  const State &state() const { return m_state; }
  void restore(const State &state);
  unsigned revision() const { return m_revision; } // changes with every edit
  const Cutscene::Reading &reading() const { return *m_reading; }
  std::shared_ptr<const Cutscene> scene() const { return {m_reading, &m_reading->scene}; } // what is right in it

  const Selection &selected() const { return m_state.selected; }
  void select(const Selection &what); // what is not there: nothing
  int size(In list) const;            // how many shots or events
  bool has(const Selection &what) const;
  const Json &json(const Selection &what) const;
  std::string typeOf(int event) const; // "" when it says none

  // The fields that one has besides where it is in time and a shot's keys; none for an event of no known type
  const std::vector<CutsceneField> &fields(const Selection &what) const;
  // As the file says it, or else as it begins
  nlohmann::json field(const Selection &what, const CutsceneField &field) const;
  bool setField(const Selection &what, const std::string &name, const nlohmann::json &value); // null takes it out

  // A shot that does not say when it begins follows the one before it, so what makes that one longer moves it along.
  // A shot stays between its neighbours; its time in the file is a thousandth of a second at the finest.
  bool setShotStart(int shot, float at);
  bool setShotSeconds(int shot, float seconds); // its keys keep their part of it
  bool moveShot(int shot, int by);              // -1 before the one before it, 1 after the next

  // The views of a shot, in its own space. A still one has one.
  struct View {
    glm::vec3 position{0.0f}, look{0.0f};
    float fov = 0.0f; // 0: the game camera's
    float blur = 0.0f, focus = 0.0f;
    std::string focusOn; // see Cutscene::Key
  };
  int keyCount(int shot) const;
  View key(int shot, int index) const;
  float keyTime(int shot, int index) const;  // seconds into the shot
  bool addShot(int after, const View &view); // -1: the first. The new one is then selected.
  bool addKey(int shot, int after, const View &view);
  bool setKey(int shot, int index, const View &view);
  bool setKeyTime(int shot, int index, float time); // between those of its neighbours
  bool removeKey(int shot, int index);              // not the only one

  bool addEvent(const std::string &type, float at, const Json &fields = Json::object());
  bool setEventStart(int event, float at);
  bool setEventSeconds(int event, float seconds);

  bool remove(const Selection &what);       // a shot or an event
  Json copyOf(const Selection &what) const; // for paste
  bool duplicate(const Selection &what);
  // A copied shot after the selected one, or a copied event at that time
  bool paste(In list, const Json &entry, float at);

  static constexpr float kLeast = 0.05f; // the shortest a shot is made by dragging, and how close two begin

private:
  std::string m_asset;
  State m_state;
  Json m_saved;
  long long m_time = 0; // when the file was written, as last seen here
  std::shared_ptr<const Cutscene::Reading> m_reading = std::make_shared<Cutscene::Reading>();
  unsigned m_revision = 0;

  Json &at(const Selection &what);
  Json &keyJson(int shot, int index);
  Json &list(In in);
  bool changed(const Selection &selected);
  bool insert(In in, int index, const Json &entry);
  bool isTimed(int shot) const;
  void keepSeconds(int shot);
  bool insertShot(int after, Json shot, float seconds, bool mayShrink);
  float roomAfter(int shot) const; // how much later those that follow it may begin
};
