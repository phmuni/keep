#pragma once
// SaveId: what a scene entity is called in save games (see engine/gameProgress.h).
//
// Each entity a scene file holds has a short id, written next to its name ("id": "3f9c1a2b"), so a save slot can say
// "the chest 3f9c1a2b of scenes/castle.json was opened" and find that chest again whatever it is renamed or moved to.
// Ids are unique within their scene file. Loading gives one to an entity whose file has none (the same id every time
// the same file loads, from its name and how many before it share the name), and saving a scene writes it down; an
// entity the editor creates gets a random one when its scene is saved. Copies (duplicate, paste) get new ones. What
// the game creates while it runs has none, and save games do not track it, except a prefab it spawned to be `saved`:
// the slot gives that one an id.
//
// `respawns`: the entity comes back when the game calls GameProgress::respawn (resting at a bonfire): its destruction
// and its saved state are forgotten. Without it, an entity the game destroyed stays gone for good in that slot (a
// picked-up item, a boss).
//
// `saved`: slots keep where the entity is (position and rotation), once it is not where its scene file puts it. What
// its script keeps (`saved = {...}`) does not depend on it.

#include "foundation/ecs/entityManager.h"
#include <glm/glm.hpp>
#include <optional>
#include <string>

struct SaveId {
  std::string id;
  bool respawns = false;
  bool saved = false;

  // The rest is the running game's (GameSave), not in scene files.
  // Where the scene file put it, noted when its scene came: in the world and relative to the parent it had
  struct Home {
    glm::vec3 position{0.0f}, rotation{0.0f};
    glm::vec3 localPosition{0.0f}, localRotation{0.0f};
    Entity parent = -1;
    std::string bone;
  };
  std::optional<Home> home;
  std::string scene;    // a spawned prefab's: the scene the slot keeps it under, by its name there
  int playthrough = -1; // GameProgress::playthrough it is part of; with another one the slot leaves it alone
};
