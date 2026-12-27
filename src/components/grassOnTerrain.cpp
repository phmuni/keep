#include "components/grassOnTerrain.h"

#include "components/grass.h"
#include "components/terrain.h"
#include "components/transform.h"
#include <cmath>
#include <optional>
#include <vector>

namespace {
// Takes out the tufts of the circle that stand on the ground (`heightAt` gives its height), to be put back with
// GrassData::add once each is moved. In the grass's own space.
std::vector<GrassData::Plant> lift(GrassData &data, const glm::vec3 &center, float radius, float depth,
                                   const std::function<std::optional<float>(float x, float z)> &heightAt) {
  std::vector<GrassData::Plant> lifted;
  const glm::vec3 around(radius, depth, radius);
  data.change(center - around, center + around, [&](GrassData::Plant &plant) {
    if (glm::distance(glm::vec2(plant.at.x, plant.at.z), glm::vec2(center.x, center.z)) > radius)
      return GrassData::Change::None;
    const std::optional<float> height = heightAt(plant.at.x, plant.at.z);
    if (!height || std::abs(*height - plant.at.y) > 0.1f)
      return GrassData::Change::None; // on something else: a rock, a bridge
    lifted.push_back(plant);
    return GrassData::Change::Removed;
  });
  return lifted;
}
} // namespace

void changeGroundUnderGrass(ComponentManager &componentManager, Terrain &ground, const glm::vec3 &origin,
                            const glm::vec3 &center, float radius, const std::function<void()> &change) {
  struct Lifted {
    Entity entity;
    glm::vec3 offset; // from the grass's own space to the world
    std::vector<GrassData::Plant> plants;
  };
  std::vector<Lifted> lifted;
  componentManager.forEachComponent<Grass>([&](Entity entity, Grass &grass) {
    if (!grass.data || grass.data->count() == 0)
      return;
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    const glm::vec3 offset = transform ? transform->position : glm::vec3(0.0f);
    const auto heightAt = [&](float x, float z) -> std::optional<float> {
      const std::optional<float> height = terrain::heightAt(ground, origin, x + offset.x, z + offset.z);
      return height ? std::optional<float>(*height - offset.y) : std::nullopt;
    };
    // Whether there is any, before making a copy of what an undo step holds
    const glm::vec3 around(radius, ground.height, radius), middle(center.x, origin.y, center.z);
    bool any = false;
    grass.data->visit(middle - offset - around, middle - offset + around,
                      [&](const GrassData::Plant &) { any = true; });
    if (any)
      lifted.push_back({entity, offset, lift(grass.edit(), middle - offset, radius, ground.height, heightAt)});
  });
  change();
  for (Lifted &each : lifted) {
    std::vector<GrassData::Plant> stays;
    for (GrassData::Plant &plant : each.plants) {
      const glm::vec3 at = plant.at + each.offset;
      if (terrain::isHoleAt(ground, origin, at.x, at.z))
        continue; // it had nothing to stand on any more
      plant.at.y = terrain::heightAt(ground, origin, at.x, at.z).value_or(at.y) - each.offset.y;
      plant.normal = terrain::normalAt(ground, origin, at.x, at.z);
      stays.push_back(plant);
    }
    componentManager.get<Grass>(each.entity).data->add(stays);
  }
}
