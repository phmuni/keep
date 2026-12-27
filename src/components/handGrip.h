#pragma once
// Hands that hold on (docs/characters.md, "Hands"): where the other hand goes on a two-handed weapon, and what a hand
// is asked to reach for (GameEntity::reachWith).

#include <glm/glm.hpp>
#include <optional>
#include <string>

enum class HandSide { Left, Right };

// On a weapon attached to a bone (or on a child of one): the place for the character's other hand. Whoever has it in
// one hand holds it with the other too, whatever the animation does with that arm. On anything else (a lever, a door's
// handle) it does nothing by itself: it is where GameEntity::reachWith puts the hand on that entity.
struct HandGrip {
  HandSide hand = HandSide::Left; // the one that comes to it
  glm::vec3 offset{0.0f};         // where the palm goes, in the entity's own space
  // Whether the hand is turned to the grip too, by `rotation` (degrees, Y-X-Z, in the entity's own space) from how it
  // is with the model at rest, its arms out to the sides. Otherwise it stays in line with the forearm.
  bool turnHand = false;
  glm::vec3 rotation{0.0f};
  float weight = 1.0f; // 0 to 1: how much of the way from the animation's arm it goes
  float time = 0.2f;   // seconds the hand takes to come to it, and to let go
  // While a window of the character's animation events with this name is open the hand is the animation's (it drinks,
  // it throws); a state with "handGrip": false does the same for all of it. Empty: no window does.
  std::string freeWindow = "handFree";
  bool enabled = true;
};

struct ReachOptions {
  glm::vec3 offset{0.0f}; // added to the target; for an entity, in its own space
  // The hand's turn, in degrees (Y-X-Z), as HandGrip::rotation: in the entity's space, or in the world's for a point.
  // Without it, an entity's HandGrip gives its own, and with none the hand stays in line with the forearm.
  std::optional<glm::vec3> rotation;
  float weight = 1.0f;
  float time = 0.25f; // seconds it takes to get there
};
