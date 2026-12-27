#pragma once
// What the painted grass does when the ground it stands on changes: under the editor's brushes, and when a game digs.

#include "components/grassData.h"
#include "foundation/ecs/componentManager.h"
#include <functional>
#include <glm/glm.hpp>

struct Terrain;

// Does `change` to the ground, at `origin`, and moves the grass that stands on it within a circle along: to its new
// height, or away where there is a hole now. The grass on something else there (a rock, a bridge) stays.
void changeGroundUnderGrass(ComponentManager &componentManager, Terrain &ground, const glm::vec3 &origin,
                            const glm::vec3 &center, float radius, const std::function<void()> &change);
