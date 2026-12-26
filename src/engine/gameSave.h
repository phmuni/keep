#pragma once
// The game API for what stays between runs: the saved values and the numbered save slots with their autosave. Lua's
// `save` table is this class (see scripting/lua), reached from C++ as engine.save().

#include "foundation/ecs/entityManager.h"
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

class Engine;
class GameProgress;
class SaveData;
struct SaveId;

class GameSave {
public:
  explicit GameSave(Engine &engine) : m_engine(engine) {}

  // Progress and settings that stay between runs, whatever the slot (see SaveData and Engine::setGameName)
  SaveData &values();

  // Save games (engine/gameProgress.h): one playthrough per numbered slot, with the slot's own values, the scene
  // entities the game destroyed (recorded by GameEntity::destroy while the game runs; scenes loaded later come without
  // them) and per-entity state (GameEntity::setSavedState). slots() is the slot in use. Until a game picks a slot
  // nothing is recorded.
  GameProgress &slots();

  // Picks the slot (from 1) and reads it; with autosave the one in use is written first if it changed, without it
  // its unsaved changes are dropped. With the game running, the
  // entities the slot says were destroyed leave the open scenes too (pick the slot before loading the level: the
  // ones another slot destroyed do not come back). False for a slot below 1.
  // The slot also keeps the world by itself: the place of the entities that are `saved` (GameEntity::setSaved) and have
  // moved, the fields their scripts declare in `saved = {...}`, and the prefabs spawned to be saved. It is read from
  // the game whenever the slot is written, a scene or area closes and the game quits, and given back when the scene
  // or area comes. After a switch from one slot to another, or once the slot in use is deleted, that starts with the
  // next scene loaded: what is open belongs to the other playthrough.
  bool useSlot(int slot);

  // Autosave, on by default: the slot saves itself as in Dark Souls, written within kAutosaveSeconds (real time,
  // while the game runs) of a change, and when the game quits. Off: only write() writes it (bonfires,
  // checkpoints), and quitting or switching slots without saving loses what changed since. An editor test session
  // (Play) never autosaves: Stop throws its progress away.
  static constexpr float kAutosaveSeconds = 1.0f;
  void setAutosave(bool enabled) { m_autosave = enabled; }
  bool autosave() const { return m_autosave; }

  // Writes the saved data (save.json) and the slot in use, noting the active scene in the slot; true if both worked
  // (no slot in use counts as worked)
  bool write();

  // A rest at a bonfire: forgets that the entities marked `respawns` were destroyed, their state and what the slot
  // keeps of them. Loading the scene brings them back. The ones that are there now and whose script has an
  // onRespawn(self) come back at once: their `saved` fields start over and the script does the rest. The others are
  // left out of the slot until their scene is loaded again, or resting would keep the wounds it heals.
  void respawn();

private:
  friend class Engine; // autosaves each frame and when the game quits
  friend class EngineEditing;
  friend class GameEntity; // GameEntity::setSavedState, savedState and setSaved
  friend class ScriptSystem;

  // The name scenes have in save slots: the active scene's file, relative to the executable's folder ("" for none)
  std::string sceneName() const;
  // The same for the scene an entity belongs to ("" for a runtime entity, or a scene with no file yet)
  std::string sceneNameOf(Entity entity) const;

  // The world kept by itself. collect reads it from the game into the slot: all of it, or without `everything` only the
  // scripts' fields as they are (no onSave called and no place looked at: what a second of play may do often).
  bool collects() const;
  void collect(bool everything);
  // A scene (or area) came: its entities are of this playthrough, and get back what the slot keeps of them
  void restoreScene(int scene);
  // An area is about to close: the spawned prefabs lying in it go with it, to come back with it
  void closeArea(int scene);
  nlohmann::json placeOf(Entity entity);
  void applyPlace(Entity entity, const nlohmann::json &place);
  void restoreSpawned(const std::string &scene);
  // The scene a spawned prefab is kept under: the loaded area it lies in, else the active one
  std::string sceneAround(Entity entity) const;
  bool isSpawned(Entity entity) const;
  // Starts (or stops) keeping a prefab the game spawned; false for what is not one
  bool setSpawnedSaved(Entity entity, bool saved);
  void enterSlot(Entity entity);
  void enterSpawned();                          // the ones spawned before a slot was picked
  void destroySpawned();                        // of the slot that was in use
  nlohmann::json fieldsOf(Entity entity) const; // what the slot keeps of its script's `saved` fields

  void updateAutosave(); // once a frame
  void writeOnQuit();

  Engine &m_engine;
  float m_autosaveWait = 0.0f; // real seconds since the slot changed, toward the next autosave
  float m_fieldsWait = 0.0f;   // toward the next look at the scripts' fields
  bool m_collecting = false;
  bool m_restoring = false; // spawning what a slot has, not something new
  bool m_autosave = true;
};
