// The game API for what stays between runs: see gameSave.h.

#include "engine/gameSave.h"

#include "components/parent.h"
#include "components/prefabInstance.h"
#include "components/saveId.h"
#include "components/transform.h"
#include "engine/engine.h"
#include "engine/gameProgress.h"
#include "engine/streamingSystem.h"
#include "foundation/config.h"
#include "foundation/logger.h"
#include "scripting/scriptSystem.h"

#include "systems/app/timeSystem.h"
#include "systems/scene/saveData.h"
#include "systems/scene/sceneSystem.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <unordered_map>
#include <unordered_set>
#include <utility>

SaveData &GameSave::values() { return m_engine.getSystemManager().getSystem<SaveData>(); }
GameProgress &GameSave::slots() { return m_engine.getSystemManager().getSystem<GameProgress>(); }

bool GameSave::useSlot(int slot) {
  GameProgress &progress = slots();
  if (slot < 1) {
    LOG_W("[Save] useSlot(%d): slots are numbered from 1", slot);
    return false;
  }
  if (slot == progress.slot())
    return true;
  const bool fromAnother = progress.slot() >= 1;
  if (m_autosave) { // without autosave, what was not saved is dropped
    collect(true);
    progress.writeIfChanged(sceneName());
  }
  if (!progress.useSlot(slot))
    return false;
  if (fromAnother)
    destroySpawned();
  m_engine.applySavedProgress(-1, !fromAnother);
  return true;
}

bool GameSave::write() {
  const bool data = values().write();
  GameProgress &progress = slots();
  collect(true);
  const bool slot = progress.slot() < 1 || progress.write(sceneName());
  return data && slot;
}

std::string GameSave::sceneName() const {
  const EntityManager &entities = m_engine.getEntityManager();
  const EntityManager::Scene *scene = entities.findScene(entities.activeScene());
  return scene && !scene->key.empty() ? EngineConfig::relativePath(scene->key) : std::string();
}

std::string GameSave::sceneNameOf(Entity entity) const {
  const EntityManager &entities = m_engine.getEntityManager();
  if (entities.isRuntime(entity)) {
    const SaveId *saveId = m_engine.tryGet<SaveId>(entity);
    return saveId ? saveId->scene : std::string();
  }
  const EntityManager::Scene *scene = entities.findScene(entities.sceneOf(entity));
  return scene && !scene->key.empty() ? EngineConfig::relativePath(scene->key) : std::string();
}

void GameSave::updateAutosave() {
  // The save slot writes itself shortly after it changes (Dark Souls style); a test session in the editor does not
  if (!m_autosave || m_engine.editing().isFrozen() || m_engine.editing().isTesting() || slots().slot() < 1) {
    m_autosaveWait = m_fieldsWait = 0.0f;
    return;
  }
  const float elapsed = m_engine.getSystemManager().getSystem<TimeSystem>().getUnscaledDeltaTime();
  // A field that a script keeps is a change like any other; where things are is not (something always moves)
  m_fieldsWait += elapsed;
  if (m_fieldsWait >= kAutosaveSeconds) {
    collect(false);
    m_fieldsWait = 0.0f;
  }
  if (!slots().isDirty()) {
    m_autosaveWait = 0.0f;
    return;
  }
  m_autosaveWait += elapsed;
  if (m_autosaveWait >= kAutosaveSeconds) {
    collect(true);
    slots().write(sceneName());
    m_autosaveWait = 0.0f;
  }
}

void GameSave::writeOnQuit() {
  // Not what an editor test session did (Stop would have thrown that away). With autosave, always (the time played
  // changes without marking the slot changed); without it, quitting is not saving: the game saves at its bonfires
  if (!m_engine.editing().isTesting() && m_autosave && slots().slot() >= 1) {
    collect(true);
    slots().write(sceneName());
  }
}

// --- The world kept by itself
// -----------------------------------------------------------------------------------------

namespace {
// Less than this from its home, an entity has not moved: a body settles a little on the ground it was put on
constexpr float kMovedUnits = 0.01f;
constexpr float kMovedDegrees = 0.5f;

bool isFinite(const glm::vec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool moved(const glm::vec3 &position, const glm::vec3 &rotation, const glm::vec3 &homePosition,
           const glm::vec3 &homeRotation) {
  if (glm::distance(position, homePosition) > kMovedUnits)
    return true;
  for (int axis = 0; axis < 3; ++axis)
    if (std::abs(std::remainder(rotation[axis] - homeRotation[axis], 360.0f)) > kMovedDegrees)
      return true;
  return false;
}

nlohmann::json toJson(const glm::vec3 &v) { return nlohmann::json::array({v.x, v.y, v.z}); }

// False for anything but three finite numbers: the file may have been edited
bool readVec3(const nlohmann::json &object, const char *key, glm::vec3 &out) {
  const auto found = object.find(key);
  if (found == object.end() || !found->is_array() || found->size() != 3)
    return false;
  glm::vec3 value;
  for (int axis = 0; axis < 3; ++axis) {
    if (!(*found)[axis].is_number())
      return false;
    value[axis] = (*found)[axis].get<float>();
  }
  if (!isFinite(value))
    return false;
  out = value;
  return true;
}

// The entities with a SaveId, in their order: what is done with them may run scripts, which add and destroy
std::vector<Entity> withSaveId(Engine &engine) {
  std::vector<Entity> entities;
  engine.getComponentManager().forEachComponent<SaveId>([&](Entity entity, SaveId &) { entities.push_back(entity); });
  std::sort(entities.begin(), entities.end());
  return entities;
}
} // namespace

bool GameSave::collects() const {
  return !m_collecting && m_engine.m_systemManager.getSystem<GameProgress>().slot() >= 1 &&
         m_engine.m_editing.m_playMode != EngineEditing::PlayMode::Editing;
}

bool GameSave::isSpawned(Entity entity) const {
  return m_engine.m_entityManager.isRuntime(entity) && m_engine.tryGet<PrefabInstance>(entity) != nullptr;
}

std::string GameSave::sceneAround(Entity entity) const {
  // What is carried, or what streaming follows, does not stay behind in an area
  const auto &streaming = m_engine.m_systemManager.getSystem<StreamingSystem>();
  Entity root = entity;
  while (const Parent *parent = m_engine.tryGet<Parent>(root))
    root = parent->entity;
  if (root != entity) { // it goes when what it is on goes
    const EntityManager::Scene *scene = m_engine.m_entityManager.findScene(m_engine.m_entityManager.sceneOf(root));
    if (scene && !scene->key.empty() && scene->id != m_engine.m_entityManager.gameSceneId())
      return EngineConfig::relativePath(scene->key);
    const SaveId *saveId = m_engine.tryGet<SaveId>(root);
    if (!saveId || !saveId->saved || !isSpawned(root))
      return sceneName();
  }
  const Transform *transform = m_engine.tryGet<Transform>(root);
  if (transform && root != streaming.focus() && root != m_engine.m_teleportEntity) {
    const std::string area = streaming.loadedAreaAt(transform->position);
    if (!area.empty())
      return EngineConfig::relativePath(area);
  }
  return sceneName();
}

nlohmann::json GameSave::placeOf(Entity entity) {
  const Transform *transform = m_engine.tryGet<Transform>(entity);
  const SaveId *saveId = m_engine.tryGet<SaveId>(entity);
  if (!transform || !saveId || !isFinite(transform->position) || !isFinite(transform->rotation))
    return nullptr;
  if (!saveId->home)
    return {{"position", toJson(transform->position)}, {"rotation", toJson(transform->rotation)}};
  const SaveId::Home &home = *saveId->home;
  const Parent *parent = m_engine.tryGet<Parent>(entity);
  const bool sameParent = (parent ? parent->entity : -1) == home.parent && (!parent || parent->bone == home.bone);
  if (parent && sameParent) { // a lever on a lift is where it is on the lift
    if (!isFinite(parent->local.position) || !isFinite(parent->local.rotation) ||
        !moved(parent->local.position, parent->local.rotation, home.localPosition, home.localRotation))
      return nullptr;
    return {
        {"position", toJson(parent->local.position)}, {"rotation", toJson(parent->local.rotation)}, {"local", true}};
  }
  if (sameParent && !moved(transform->position, transform->rotation, home.position, home.rotation))
    return nullptr;
  return {{"position", toJson(transform->position)}, {"rotation", toJson(transform->rotation)}};
}

void GameSave::applyPlace(Entity entity, const nlohmann::json &place) {
  glm::vec3 position, rotation;
  Transform *transform = m_engine.tryGet<Transform>(entity);
  if (!transform || !readVec3(place, "position", position) || !readVec3(place, "rotation", rotation))
    return;
  const auto local = place.find("local");
  if (local != place.end() && local->is_boolean() && local->get<bool>()) {
    if (Parent *parent = m_engine.tryGet<Parent>(entity)) {
      parent->local.position = position;
      parent->local.rotation = rotation;
    }
    return; // (its scene no longer puts it on anything: it stays where the scene has it)
  }
  transform->position = position;
  transform->rotation = rotation;
}

void GameSave::collect(bool everything) {
  if (!collects())
    return;
  struct Collecting { // what a script does in onSave may ask for a write again
    bool &flag;
    explicit Collecting(bool &f) : flag(f) { flag = true; }
    ~Collecting() { flag = false; }
  } collecting(m_collecting);
  GameProgress &progress = slots();
  auto &scripts = m_engine.m_systemManager.getSystem<ScriptSystem>();
  if (everything) // a child moved this frame: its place on its parent is of the last one
    m_engine.m_systemManager.getSystem<TransformSystem>().updateHierarchy(m_engine.m_componentManager);
  const int playthrough = progress.playthrough();
  std::unordered_map<int, std::string> sceneNames; // of the scenes' entities: a path is not worked out for each
  const auto nameOf = [&](Entity entity, const SaveId &saveId) -> const std::string & {
    if (m_engine.m_entityManager.isRuntime(entity))
      return saveId.scene;
    const auto [found, isNew] = sceneNames.try_emplace(m_engine.m_entityManager.sceneOf(entity));
    if (isNew)
      found->second = sceneNameOf(entity);
    return found->second;
  };
  for (Entity entity : withSaveId(m_engine)) {
    const auto mine = [&]() -> SaveId * {
      SaveId *saveId = m_engine.m_entityManager.isAlive(entity) ? m_engine.tryGet<SaveId>(entity) : nullptr;
      return saveId && !saveId->id.empty() && saveId->playthrough == playthrough ? saveId : nullptr;
    };
    if (!mine())
      continue;
    const std::optional<nlohmann::json> fields = scripts.savedFields(entity, everything);
    SaveId *saveId = mine(); // the script's onSave may have done anything
    if (!saveId)
      continue;
    if (!fields && !everything)
      continue;
    const bool spawned = isSpawned(entity);
    if (spawned && everything) {
      const std::string scene = sceneAround(entity);
      if (!scene.empty() && scene != saveId->scene) {
        progress.moveEntity(saveId->id, saveId->scene, scene);
        saveId->scene = scene;
      }
    }
    const std::string &scene = nameOf(entity, *saveId);
    nlohmann::json kept = progress.kept(scene, saveId->id);
    if (!fields && !spawned && !saveId->saved && kept.empty())
      continue; // most of a scene
    if (fields) {
      nlohmann::json now = nlohmann::json::object();
      for (const auto &[name, value] : fields->items()) {
        if (!value.is_null())
          now[name] = value;
        else if (kept.contains("fields") && kept["fields"].is_object() && kept["fields"].contains(name))
          now[name] = kept["fields"][name]; // what it holds cannot be saved: the last that could stays
      }
      if (now.empty())
        kept.erase("fields");
      else
        kept["fields"] = std::move(now);
    }
    if (everything) {
      const nlohmann::json place = saveId->saved ? placeOf(entity) : nlohmann::json();
      if (place.is_null())
        kept.erase("place");
      else
        kept["place"] = place;
    }
    if (spawned)
      kept["prefab"] = m_engine.tryGet<PrefabInstance>(entity)->path;
    progress.setKept(scene, saveId->id, saveId->respawns, kept);
  }
}

nlohmann::json GameSave::fieldsOf(Entity entity) const {
  const GameProgress &progress = m_engine.m_systemManager.getSystem<GameProgress>();
  const SaveId *saveId = m_engine.tryGet<SaveId>(entity);
  if (progress.slot() < 1 || !saveId || saveId->id.empty() || saveId->playthrough != progress.playthrough())
    return nlohmann::json::object();
  const nlohmann::json kept = progress.kept(sceneNameOf(entity), saveId->id);
  const auto fields = kept.find("fields");
  return fields != kept.end() && fields->is_object() ? *fields : nlohmann::json::object();
}

void GameSave::restoreScene(int sceneId) {
  const EntityManager::Scene *scene = m_engine.m_entityManager.findScene(sceneId);
  if (!scene || scene->key.empty())
    return;
  const GameProgress &progress = slots();
  auto &scripts = m_engine.m_systemManager.getSystem<ScriptSystem>();
  const std::string name = EngineConfig::relativePath(scene->key);
  bool places = false;
  for (Entity entity : m_engine.m_entityManager.entitiesOf(sceneId)) {
    SaveId *saveId = m_engine.tryGet<SaveId>(entity);
    if (!saveId)
      continue;
    const Transform *transform = m_engine.tryGet<Transform>(entity);
    if (!saveId->home && transform) {
      SaveId::Home home{transform->position, transform->rotation};
      if (const Parent *parent = m_engine.tryGet<Parent>(entity)) {
        home.localPosition = parent->local.position;
        home.localRotation = parent->local.rotation;
        home.parent = parent->entity;
        home.bone = parent->bone;
      }
      saveId->home = home;
    }
    saveId->playthrough = progress.playthrough();
    if (progress.slot() < 1 || saveId->id.empty())
      continue;
    const nlohmann::json kept = progress.kept(name, saveId->id);
    if (const auto place = kept.find("place"); place != kept.end() && place->is_object()) {
      saveId->saved = true; // the game may have said so while it ran
      applyPlace(entity, *place);
      places = true;
    }
    if (const auto fields = kept.find("fields"); fields != kept.end() && fields->is_object())
      scripts.restoreFields(entity, *fields); // of a script that runs already; one that has not started asks itself
  }
  if (places)
    m_engine.m_systemManager.getSystem<TransformSystem>().updateHierarchy(m_engine.m_componentManager);
  if (progress.slot() >= 1)
    restoreSpawned(name);
}

void GameSave::restoreSpawned(const std::string &scene) {
  const GameProgress &progress = slots();
  const std::vector<std::string> ids = progress.spawnedIn(scene);
  if (ids.empty())
    return;
  std::unordered_set<std::string> there;
  for (Entity entity : withSaveId(m_engine))
    if (const SaveId *saveId = m_engine.tryGet<SaveId>(entity); saveId->playthrough == progress.playthrough())
      there.insert(saveId->id);
  for (const std::string &id : ids) {
    if (there.count(id))
      continue;
    const nlohmann::json kept = progress.kept(scene, id);
    const auto place = kept.find("place");
    glm::vec3 position, rotation;
    if (place == kept.end() || !place->is_object() || !readVec3(*place, "position", position) ||
        !readVec3(*place, "rotation", rotation)) {
      LOG_W("[Save] The slot does not say where %s of %s is; it is left out", id.c_str(), scene.c_str());
      continue;
    }
    m_restoring = true; // it has its id already
    GameEntity entity = m_engine.spawn(kept["prefab"].get<std::string>(), position, rotation);
    m_restoring = false;
    if (!entity.valid())
      continue; // the log says why; the slot keeps it, for a prefab that is back
    entity.setPosition(position);
    entity.setRotation(rotation); // (spawn adds the prefab's own to it)
    SaveId *saveId = m_engine.tryGet<SaveId>(entity.id());
    if (!saveId)
      saveId = &m_engine.m_componentManager.addInPlace<SaveId>(entity.id());
    saveId->id = id;
    saveId->saved = true;
    saveId->scene = scene;
    saveId->playthrough = progress.playthrough();
  }
  m_engine.m_systemManager.getSystem<TransformSystem>().updateHierarchy(m_engine.m_componentManager);
}

void GameSave::closeArea(int sceneId) {
  if (!collects())
    return;
  collect(true);
  const EntityManager::Scene *scene = m_engine.m_entityManager.findScene(sceneId);
  if (!scene || scene->key.empty() || sceneId == m_engine.m_entityManager.activeScene())
    return;
  const std::string name = EngineConfig::relativePath(scene->key);
  for (Entity entity : withSaveId(m_engine)) {
    const SaveId *saveId = m_engine.m_entityManager.isAlive(entity) ? m_engine.tryGet<SaveId>(entity) : nullptr;
    if (saveId && isSpawned(entity) && !saveId->id.empty() && saveId->scene == name &&
        saveId->playthrough == slots().playthrough())
      m_engine.m_systemManager.getSystem<SceneSystem>().destroyEntity(entity);
  }
}

bool GameSave::setSpawnedSaved(Entity entity, bool saved) {
  SaveId *saveId = m_engine.tryGet<SaveId>(entity);
  if (!saved) {
    if (!saveId)
      return true;
    if (!saveId->id.empty() && saveId->playthrough == slots().playthrough())
      slots().forgetEntity(saveId->scene, saveId->id);
    saveId->id.clear();
    saveId->scene.clear();
    saveId->saved = false;
    return true;
  }
  if (!isSpawned(entity)) {
    LOG_W("[Save] %s cannot be saved: of what the game creates, only prefabs it spawned can be made again",
          m_engine.entity(entity).describe().c_str());
    return false;
  }
  if (!saveId)
    saveId = &m_engine.m_componentManager.addInPlace<SaveId>(entity);
  if (saveId->saved && !saveId->id.empty())
    return true;
  saveId->saved = true;
  enterSlot(entity);
  return true;
}

void GameSave::enterSlot(Entity entity) {
  GameProgress &progress = slots();
  if (m_restoring || progress.slot() < 1 || m_engine.m_editing.m_playMode == EngineEditing::PlayMode::Editing)
    return; // when one is picked, or at Play
  const std::string scene = sceneAround(entity);
  if (scene.empty()) {
    LOG_W("[Save] %s is not saved: the open scene has no file", m_engine.entity(entity).describe().c_str());
    return;
  }
  SaveId *saveId = m_engine.tryGet<SaveId>(entity);
  saveId->id = progress.newSpawnId();
  saveId->scene = scene;
  saveId->playthrough = progress.playthrough();
  // At once, so the autosave has it in a second
  nlohmann::json kept = {{"prefab", m_engine.tryGet<PrefabInstance>(entity)->path}};
  if (const nlohmann::json place = placeOf(entity); !place.is_null())
    kept["place"] = place;
  progress.setKept(scene, saveId->id, saveId->respawns, kept);
}

void GameSave::enterSpawned() {
  for (Entity entity : withSaveId(m_engine))
    if (const SaveId *saveId = m_engine.tryGet<SaveId>(entity);
        saveId->saved && saveId->id.empty() && isSpawned(entity))
      enterSlot(entity);
}

void GameSave::destroySpawned() {
  for (Entity entity : withSaveId(m_engine)) {
    const SaveId *saveId = m_engine.m_entityManager.isAlive(entity) ? m_engine.tryGet<SaveId>(entity) : nullptr;
    if (saveId && saveId->saved && !saveId->id.empty() && isSpawned(entity))
      m_engine.m_systemManager.getSystem<SceneSystem>().destroyEntity(entity);
  }
}

void GameSave::respawn() {
  GameProgress &progress = slots();
  progress.respawn();
  if (m_engine.m_editing.m_playMode == EngineEditing::PlayMode::Editing)
    return;
  std::vector<std::pair<Entity, bool>> back; // and whether it is of this playthrough
  for (Entity entity : withSaveId(m_engine))
    if (SaveId *saveId = m_engine.tryGet<SaveId>(entity); saveId->respawns) {
      const bool mine = saveId->playthrough == progress.playthrough();
      if (mine)
        saveId->playthrough = -1;
      back.emplace_back(entity, mine);
    }
  auto &scripts = m_engine.m_systemManager.getSystem<ScriptSystem>();
  for (const auto &[entity, mine] : back) {
    if (!m_engine.m_entityManager.isAlive(entity) || !scripts.respawned(entity) || !mine)
      continue;
    if (SaveId *saveId = m_engine.m_entityManager.isAlive(entity) ? m_engine.tryGet<SaveId>(entity) : nullptr)
      saveId->playthrough = progress.playthrough();
  }
}
