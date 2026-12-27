#pragma once
// The game API for cutscenes: the entrance of a boss, a door that opens. Lua's `cutscene` table is this class (see
// scripting/lua), reached from C++ as engine.cutscene().
//
// A cutscene (engine/cutscene.h, docs/cutscenes.md) is camera shots and a timeline of animations, sounds, moves, screen
// effects and calls to scripts. While it plays the game reads no input and its documents are hidden (both can be left
// on); the world goes on, so what should wait (the AI of an enemy) asks isPlaying(). At the end the player has the
// control at once, and the view glides back to the game's camera.
//
// Only what is seen changes: the game's camera (engine.camera(), the Camera component) goes on under it, with what it
// follows, and answers as if there were no cutscene.
//
// It runs on game time: a pause holds it, slow motion slows it. One plays at a time. It ends with its scene: another
// scene loaded in its place, or the editor's Stop, stops it. Nothing of it is saved.

#include "components/camera.h"
#include "engine/cutscene.h"
#include "engine/cutsceneView.h"
#include "engine/gameEntity.h"
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class Engine;

struct CutsceneOptions {
  // It is over: at its end, or because it was skipped. Not called by stop() nor when its scene goes.
  std::function<void(bool skipped)> onEnd;
  // Its "call" events that name no entity: the function's name and what the file gives it. `skipped`: the player
  // skipped past it, so only what is to last matters.
  std::function<void(const std::string &name, const nlohmann::json &with, bool skipped)> onEvent;
};

class GameCutscene {
public:
  explicit GameCutscene(Engine &engine) : m_engine(engine) {}

  // Plays a file under assets/ ("cutscenes/boss_intro.json"), or one made in code (see Cutscene::prepare). One that is
  // playing is skipped to its end first. False, with the reason in the log, when it cannot be read or has nothing in
  // it.
  bool play(std::string_view path, const CutsceneOptions &options = {});
  bool play(const Cutscene &scene, const CutsceneOptions &options = {});
  // Jumps to the end, as the player does with Enter, Space or the south button: everything that lasts happens at once
  // (what moves gets there, doors are open, calls are made with `skipped`), then onEnd(true)
  void skip();
  // Ends it where it is: nothing more of it happens, and onEnd is not called
  void stop();
  bool isPlaying() const { return m_run != nullptr; }
  // Seconds into the one playing, and how long it is; 0 with none
  float time() const;
  float length() const;

private:
  friend class Engine;
  friend class EngineEditing;

  // An entity a shot is about: where it was last, for when it goes away
  struct Anchor {
    Entity entity = -1;
    std::optional<ShotSpace::Anchor> place; // nothing: it never was there
  };
  struct Move {
    GameEntity entity;
    TweenProperty property;
    glm::vec3 target;
    int tween;
    std::shared_ptr<bool> done;
    float ends; // in the time of the cutscene
  };
  struct Run {
    Cutscene scene;
    CutsceneOptions options;
    float time = 0.0f;
    float realTime = 0.0f;
    size_t nextEvent = 0;
    int shot = -1; // the one on, -1: the game's camera still
    Camera from;   // what was shown when it began
    bool ending = false;
    bool stopped = false; // by stop(), maybe from a call it was making
    std::map<std::string, Anchor> anchors;
    std::set<std::string> missing; // entities already told about
    std::vector<Move> moves;
    std::vector<uint32_t> sounds;
    std::set<std::string> effects;
    std::map<Entity, std::string> clips; // the last one played on each, when it does not loop
  };

  // The engine's: each frame, with game time and real time; and what is seen, once the game's camera is in its place
  void tick(float seconds, float realSeconds);
  void updateView(float seconds);
  bool blocksInput() const { return m_run && m_run->scene.blockInput; }
  bool hidesUI() const { return m_run && m_run->scene.hideUI; }

  bool wantsSkip(const Run &run) const;
  void happen(Run &run, const Cutscene::Event &event, bool skipped);
  void call(Run &run, const Cutscene::Event &event, bool skipped);
  void beginMove(Run &run, GameEntity entity, const Cutscene::Event &event);
  void arrive(Run &run, float until); // what should have got where it goes by then does
  void toClipEnd(Entity entity, const std::string &clip);
  void conclude(const std::shared_ptr<Run> &run); // to its final state, skipped
  void finish(const std::shared_ptr<Run> &run, bool skipped);
  void clearEffects(Run &run, float seconds);
  GameEntity named(Run &run, const std::string &name);
  std::optional<ShotSpace::Anchor> anchor(Run &run, const std::string &name);
  // What the run shows now; nothing while it leaves the game's camera. `cut`: it is another place at once.
  std::optional<Camera> shownBy(Run &run, const Camera &game, bool &cut);

  Engine &m_engine;
  std::shared_ptr<Run> m_run;   // shared: a callback may play another or stop this one while it runs
  bool m_replacing = false;     // one is being brought to its end for another to play
  std::optional<Camera> m_last; // what was seen last, in the world
  bool m_showing = false;       // that was not the game's camera
  // Going back to the game's camera, from `m_backFrom`; no seconds: not going
  float m_backSeconds = 0.0f, m_backTime = 0.0f;
  Camera m_backFrom;
};
