// Nested prefabs: a prefab file holding instances of other prefabs, as references with the overrides it makes to them.
// Files built here live in a temporary folder; the fixtures (tests/fixtures/prefabs) are only read.

#include "components/model.h"
#include "components/name.h"
#include "components/prefabInstance.h"
#include "describe.h"
#include "engine/engine.h"
#include "systems/scene/sceneSerializer.h"
#include "testing.h"
#include <filesystem>
#include <fstream>
#include <memory>

namespace {
using nlohmann::json;

const char *kStreet = "../tests/fixtures/prefabs/street.json";
const char *kCycleA = "../tests/fixtures/prefabs/cycle_a.json";
const char *kCycleSelf = "../tests/fixtures/prefabs/cycle_self.json";

struct Files {
  std::string dir, door, house, scene;
};

// The entity named `name` at or below `root`; -1 if none
Entity named(Engine &engine, Entity root, const std::string &name) {
  std::vector<Entity> pending{root};
  for (size_t i = 0; i < pending.size(); ++i) {
    const Name *entityName = engine.tryGet<Name>(pending[i]);
    if (entityName && entityName->name == name)
      return pending[i];
    for (const GameEntity &child : engine.entity(pending[i]).children())
      pending.push_back(child.id());
  }
  return -1;
}

float opacity(Engine &engine, Entity entity) { return engine.get<Model>(entity).opacity; }

json readJson(const std::string &path) {
  std::ifstream in(path);
  return json::parse(in);
}

void editFile(const std::string &path, const std::function<void(json &)> &edit) {
  json file = readJson(path);
  edit(file);
  std::ofstream out(path);
  out << file.dump(2);
}

std::string readText(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The entry of a prefab file that holds a nested instance (the first one)
size_t nestedEntry(const json &file) {
  for (size_t i = 0; i < file["entities"].size(); ++i)
    if (file["entities"][i]["components"].contains("PrefabInstance"))
      return i;
  return file["entities"].size();
}

std::vector<Entity> roots(Engine &engine) {
  std::vector<Entity> found;
  engine.getComponentManager().forEachComponent<PrefabInstance>(
      [&](Entity entity, PrefabInstance &) { found.push_back(entity); });
  std::sort(found.begin(), found.end());
  return found;
}

// door.json: Door (a box) with a Handle. house.json: House with a Wall and a Door instance whose opacity it sets to
// 0.5.
Files makeHouse(Engine &engine, const std::string &name) {
  Files files;
  files.dir = testing::tempDir(name);
  files.door = files.dir + "/door.json";
  files.house = files.dir + "/house.json";
  files.scene = files.dir + "/scene.json";
  auto &serializer = engine.getSceneSerializer();

  GameEntity door = engine.create("Door", Desc("box"));
  GameEntity handle = engine.create("Handle", Desc("sphere").at(0, 1, 0));
  CHECK(handle.setParent(door));
  CHECK(serializer.applyInstance(door.id(), files.door));
  door.destroy();

  const Entity inner = serializer.instantiate(files.door)[0];
  engine.get<Model>(inner).opacity = 0.5f;
  GameEntity house = engine.create("House", Desc("box").at(0, 0, 0));
  GameEntity wall = engine.create("Wall", Desc("box").at(0, 0, 3));
  CHECK(wall.setParent(house));
  engine.get<Transform>(inner).position = glm::vec3(2, 0, 0);
  CHECK(engine.entity(inner).setParent(house));
  CHECK(serializer.applyInstance(house.id(), files.house));
  house.destroy(); // takes its children, the door instance too
  return files;
}
} // namespace

TEST_CASE(nested_prefab_is_saved_as_a_reference) {
  const Files files = makeHouse(engine, "nested_save");
  const json house = readJson(files.house);
  // House, Wall and the door: the door's own Handle is not copied into the house file
  CHECK_EQ(house["entities"].size(), size_t(3));
  const size_t at = nestedEntry(house);
  CHECK(at < house["entities"].size());
  const json &link = house["entities"][at]["components"];
  CHECK(link["PrefabInstance"]["path"].get<std::string>().find("door.json") != std::string::npos);
  CHECK(link["PrefabInstance"].contains("overrides")); // the opacity this prefab sets
  CHECK(!link.contains("Model"));
  CHECK(link.contains("Parent"));
  CHECK_EQ(readText(files.house).find("Handle"), std::string::npos);

  // Instantiating brings the door's entities in, linked at both levels
  auto &serializer = engine.getSceneSerializer();
  const auto placed = serializer.instantiate(files.house);
  CHECK_EQ(placed.size(), size_t(4)); // House, Wall, Door, Handle
  const Entity top = placed[0];
  const Entity door = named(engine, top, "Door");
  const Entity handle = named(engine, top, "Handle");
  CHECK(door != -1);
  CHECK(handle != -1);
  CHECK_EQ(engine.entity(handle).parent().id(), door);
  CHECK_EQ(serializer.instanceRoot(handle), door);
  CHECK_EQ(serializer.instanceRoot(door), door);
  CHECK_EQ(serializer.instanceRoot(named(engine, top, "Wall")), top);
  CHECK_EQ(serializer.enclosingInstance(door), top);
  CHECK_EQ(serializer.enclosingInstance(top), Entity(-1));
  CHECK_EQ(roots(engine).size(), size_t(2));
  CHECK_NEAR(opacity(engine, door), 0.5f, 1e-5f); // the house's override of the door
  CHECK_NEAR(opacity(engine, handle), 1.0f, 1e-5f);
  CHECK(serializer.instanceOverrides(top).empty());
  CHECK(serializer.instanceOverrides(door).empty());

  // spawn moves everything with the root
  const Entity moved = engine.spawn(files.house, glm::vec3(10, 0, 0)).id();
  CHECK_NEAR(engine.get<Transform>(named(engine, moved, "Handle")).position.x, 12.0f, 1e-3f);
}

TEST_CASE(nested_prefab_follows_an_inner_file_edit) {
  const Files files = makeHouse(engine, "nested_follow");
  auto &serializer = engine.getSceneSerializer();
  const Entity a = serializer.instantiate(files.house)[0];
  const Entity b = serializer.instantiate(files.house)[0];
  const Entity alone = serializer.instantiate(files.door)[0];
  // b changes the handle of its door; a changes nothing
  engine.get<Model>(named(engine, b, "Handle")).opacity = 0.2f;
  CHECK_EQ(serializer.instanceOverrides(b).size(), size_t(1));

  editFile(files.door, [](json &file) {
    file["entities"][0]["components"]["Model"]["opacity"] = 0.9;
    file["entities"][1]["components"]["Model"]["opacity"] = 0.6;
  });
  CHECK_EQ(serializer.refreshPrefabs(), size_t(3)); // both houses and the door on its own
  CHECK_NEAR(opacity(engine, named(engine, a, "Handle")), 0.6f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, b, "Handle")), 0.2f, 1e-5f); // b's override stays
  CHECK_NEAR(opacity(engine, named(engine, a, "Door")), 0.5f, 1e-5f); // the house sets the door's opacity: not the file
  CHECK_NEAR(opacity(engine, alone), 0.9f, 1e-5f);
  CHECK(serializer.instanceOverrides(a).empty());

  // A part new in the inner file shows up in the houses too
  editFile(files.door, [](json &file) {
    json knob = file["entities"][1];
    knob["name"] = "Knob";
    file["entities"].push_back(knob);
  });
  CHECK_EQ(serializer.refreshPrefabs(), size_t(3));
  CHECK(named(engine, a, "Knob") != -1);
  CHECK_EQ(serializer.instanceRoot(named(engine, b, "Knob")), named(engine, b, "Door"));
  CHECK(serializer.instanceOverrides(a).empty());
  CHECK_EQ(serializer.refreshPrefabs(), size_t(0));
}

TEST_CASE(nested_prefab_overrides_stack_in_three_layers) {
  const Files files = makeHouse(engine, "nested_layers");
  auto &serializer = engine.getSceneSerializer();
  const Entity a = serializer.instantiate(files.house)[0];
  const Entity b = serializer.instantiate(files.house)[0];
  const Entity alone = serializer.instantiate(files.door)[0];
  const Entity doorA = named(engine, a, "Door"), doorB = named(engine, b, "Door");
  // door file 1.0 < the house's 0.5 < the scene's 0.2 on a's door
  engine.get<Model>(doorA).opacity = 0.2f;
  CHECK_NEAR(opacity(engine, doorB), 0.5f, 1e-5f);
  CHECK_NEAR(opacity(engine, alone), 1.0f, 1e-5f);
  CHECK_EQ(serializer.instanceOverrides(a).size(), size_t(1));     // seen from the house instance...
  CHECK_EQ(serializer.instanceOverrides(doorA).size(), size_t(1)); // ...and from the nested one

  // The door file changes: only what no layer above sets follows
  editFile(files.door, [](json &file) { file["entities"][0]["components"]["Model"]["opacity"] = 0.9; });
  serializer.refreshPrefabs();
  CHECK_NEAR(opacity(engine, doorA), 0.2f, 1e-5f);
  CHECK_NEAR(opacity(engine, doorB), 0.5f, 1e-5f);
  CHECK_NEAR(opacity(engine, alone), 0.9f, 1e-5f);

  // The house stops overriding it: b follows the door file now, a keeps the scene's value
  const size_t doorAt = nestedEntry(readJson(files.house));
  editFile(files.house,
           [](json &file) { file["entities"][nestedEntry(file)]["components"]["PrefabInstance"].erase("overrides"); });
  CHECK_EQ(serializer.refreshPrefabs(), size_t(2));
  CHECK_NEAR(opacity(engine, doorA), 0.2f, 1e-5f);
  CHECK_NEAR(opacity(engine, doorB), 0.9f, 1e-5f);

  // And a scene saves the layers it owns: only a's change, addressed by the nested key
  CHECK(testing::saveWholeScene(engine, files.scene));
  const json scene = readJson(files.scene);

  int withOverrides = 0;
  for (const json &entry : scene["entities"]) {
    const json &components = entry["components"];
    if (components.contains("PrefabInstance") &&
        !components["PrefabInstance"].value("overrides", json::array()).empty()) {
      ++withOverrides;
      CHECK_EQ(components["PrefabInstance"]["overrides"].size(), size_t(1));
      const std::string path = components["PrefabInstance"]["overrides"][0]["path"].get<std::string>();
      CHECK(path.rfind("/" + std::to_string(doorAt) + "/components/Model", 0) == 0); // the house's entry of the door
    }
  }
  CHECK_EQ(withOverrides, 1);
}

TEST_CASE(nested_prefab_scene_round_trip) {
  const size_t base = engine.getEntityManager().entities().size(); // what the engine starts with
  const Files files = makeHouse(engine, "nested_scene");
  auto &serializer = engine.getSceneSerializer();
  const Entity a = serializer.instantiate(files.house)[0];
  engine.get<Transform>(a).position = glm::vec3(5, 0, 0);
  engine.get<Model>(named(engine, a, "Door")).opacity = 0.2f;
  engine.get<Model>(named(engine, a, "Handle")).opacity = 0.3f;
  engine.get<Model>(named(engine, a, "Wall")).opacity = 0.7f;
  CHECK(testing::saveWholeScene(engine, files.scene));

  // The scene holds everything in full, plus the links
  const json scene = readJson(files.scene);
  CHECK_EQ(scene["entities"].size(), base + 4);
  bool outerPart = false;
  for (const json &entry : scene["entities"])
    if (entry["components"].contains("PrefabPart") && entry["components"]["PrefabPart"].contains("outer"))
      outerPart = true;
  CHECK(outerPart);

  // The inner file changes while the scene is not loaded
  editFile(files.door, [](json &file) {
    file["entities"][1]["components"]["Model"]["opacity"] = 0.6;
    file["entities"][1]["name"] = "Grip";
  });
  engine.loadScene(files.scene);
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine, files, base]() {
    auto &serializer = engine.getSceneSerializer();
    const auto all = roots(engine);
    CHECK_EQ(all.size(), size_t(2));
    const Entity top = all[0];
    CHECK_EQ(serializer.enclosingInstance(all[1]), top);
    CHECK_NEAR(engine.get<Transform>(top).position.x, 5.0f, 1e-5f);
    const Entity door = named(engine, top, "Door");
    CHECK_NEAR(opacity(engine, door), 0.2f, 1e-5f); // the scene's override, kept
    CHECK_NEAR(opacity(engine, named(engine, top, "Wall")), 0.7f, 1e-5f);
    const Entity grip = named(engine, top, "Grip"); // the inner file's change reached the loaded scene
    CHECK(grip != -1);
    CHECK_EQ(named(engine, top, "Handle"), Entity(-1));
    CHECK_NEAR(opacity(engine, grip), 0.3f, 1e-5f);                // renamed by the file; its opacity is the scene's
    CHECK_EQ(serializer.instanceOverrides(top).size(), size_t(3)); // the door's, the handle's and the wall's opacity
    CHECK_EQ(engine.getEntityManager().entities().size(), base + 4);

    // Both files gone: the scene's own data stands, nested entities included
    CHECK(testing::saveWholeScene(engine, files.scene));
    std::filesystem::remove(files.door);
    engine.loadScene(files.scene);
  });
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load without the door", 300);
  steps.step(1, [&engine, files, base]() {
    const auto all = roots(engine);
    CHECK_EQ(all.size(), size_t(2));
    const Entity top = all[0];
    CHECK_EQ(engine.getEntityManager().entities().size(), base + 4);
    CHECK_NEAR(opacity(engine, named(engine, top, "Door")), 0.2f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, top, "Grip")), 0.3f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, top, "Wall")), 0.7f, 1e-5f);
    CHECK_EQ(engine.getSceneSerializer().instanceOverrides(top).size(),
             size_t(1)); // only the wall: the door is not known
    CHECK(testing::saveWholeScene(engine, files.scene));
    std::filesystem::remove(files.house);
    engine.loadScene(files.scene);
  });
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load without either", 300);
  steps.step(1, [&engine, base]() {
    const auto all = roots(engine);
    CHECK_EQ(all.size(), size_t(2));
    CHECK_EQ(engine.getEntityManager().entities().size(), base + 4);
    CHECK_NEAR(opacity(engine, named(engine, all[0], "Door")), 0.2f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, all[0], "Wall")), 0.7f, 1e-5f);
  });
}

namespace {
struct ApplyState {
  Files files;
  Entity a = -1, b = -1;
  std::string doorBefore, houseBefore;
};
} // namespace

TEST_CASE(nested_prefab_apply_to_inner_and_outer_with_undo) {
  auto state = std::make_shared<ApplyState>();
  state->files = makeHouse(engine, "nested_apply");
  steps.step(1, [&engine, state]() {
    auto &serializer = engine.getSceneSerializer();
    state->a = serializer.instantiate(state->files.house)[0];
    state->b = serializer.instantiate(state->files.house)[0];
    state->doorBefore = readText(state->files.door);
    state->houseBefore = readText(state->files.house);
    const Entity doorA = named(engine, state->a, "Door");
    engine.get<Model>(doorA).opacity = 0.2f;
    engine.get<Model>(named(engine, state->a, "Handle")).opacity = 0.3f;

    // Apply on the nested root writes the door file only
    engine.editing().beginCheckpoint();
    CHECK(serializer.applyInstance(doorA));
    engine.editing().endCheckpoint();
    CHECK_EQ(readText(state->files.house), state->houseBefore);
    CHECK(readText(state->files.door) != state->doorBefore);
    const json door = readJson(state->files.door);
    CHECK_NEAR(door["entities"][0]["components"]["Model"]["opacity"].get<float>(), 0.2f, 1e-5f);
    CHECK_NEAR(door["entities"][1]["components"]["Model"]["opacity"].get<float>(), 0.3f, 1e-5f);
    CHECK_EQ(serializer.enclosingInstance(doorA), state->a);                     // still part of the house instance
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Handle")), 0.3f, 1e-5f); // the other house follows
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Door")), 0.5f, 1e-5f);   // its own house override holds
    CHECK(engine.editing().canUndo());
    engine.editing().undo();
  });
  steps.step(2, [&engine, state]() {
    // The door file and everything that followed it are back
    CHECK_EQ(readText(state->files.door), state->doorBefore);
    CHECK_EQ(readText(state->files.house), state->houseBefore);
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Handle")), 1.0f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, state->a, "Handle")), 0.3f, 1e-5f); // the scene's own change is back too
    CHECK_EQ(engine.getSceneSerializer().refreshPrefabs(), size_t(0));
    CHECK(engine.editing().canRedo());
    engine.editing().redo();
  });
  steps.step(2, [&engine, state]() {
    CHECK(readText(state->files.door) != state->doorBefore);
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Handle")), 0.3f, 1e-5f);
    CHECK_EQ(engine.getSceneSerializer().refreshPrefabs(), size_t(0));
    engine.editing().undo();
  });
  steps.step(2, [&engine, state]() {
    // Apply on the outer root writes the house file: the door's differences become the house's override of it
    auto &serializer = engine.getSceneSerializer();
    CHECK_EQ(readText(state->files.door), state->doorBefore);
    CHECK_NEAR(opacity(engine, named(engine, state->a, "Handle")), 0.3f, 1e-5f);
    engine.editing().beginCheckpoint();
    CHECK(serializer.applyInstance(state->a));
    engine.editing().endCheckpoint();
    CHECK_EQ(readText(state->files.door), state->doorBefore); // the door file is not touched
    const json house = readJson(state->files.house);
    CHECK_EQ(house["entities"].size(), size_t(3));
    CHECK(house["entities"][nestedEntry(house)]["components"]["PrefabInstance"]["overrides"].size() >= size_t(2));
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Door")), 0.2f, 1e-5f); // the other house follows
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Handle")), 0.3f, 1e-5f);
    CHECK(serializer.instanceOverrides(state->a).empty());
    engine.editing().undo();
  });
  steps.step(2, [&engine, state]() {
    CHECK_EQ(readText(state->files.house), state->houseBefore);
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Door")), 0.5f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Handle")), 1.0f, 1e-5f);
    CHECK_EQ(engine.getSceneSerializer().refreshPrefabs(), size_t(0));
    engine.editing().redo();
  });
  steps.step(2, [&engine, state]() {
    CHECK(readText(state->files.house) != state->houseBefore);
    CHECK_NEAR(opacity(engine, named(engine, state->b, "Door")), 0.2f, 1e-5f);
    CHECK_EQ(engine.getSceneSerializer().refreshPrefabs(), size_t(0));
  });
}

TEST_CASE(nested_prefab_revert_and_unpack_at_each_level) {
  const Files files = makeHouse(engine, "nested_revert");
  auto &serializer = engine.getSceneSerializer();
  const Entity a = serializer.instantiate(files.house)[0];
  const Entity doorA = named(engine, a, "Door");
  engine.get<Model>(doorA).opacity = 0.2f;
  engine.get<Model>(named(engine, a, "Handle")).opacity = 0.3f;
  engine.get<Model>(named(engine, a, "Wall")).opacity = 0.7f;
  CHECK_EQ(serializer.instanceOverrides(a).size(), size_t(3));
  CHECK_EQ(serializer.instanceOverrides(doorA).size(), size_t(2));

  // Revert on the nested root: back to what the house makes of the door (0.5), the wall untouched
  serializer.revertInstance(doorA);
  CHECK_NEAR(opacity(engine, doorA), 0.5f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, a, "Handle")), 1.0f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, a, "Wall")), 0.7f, 1e-5f);
  CHECK(serializer.instanceOverrides(doorA).empty());
  CHECK_EQ(serializer.instanceOverrides(a).size(), size_t(1));

  // Revert on the outer root: everything below it too, down to the file (door file + the house's override)
  engine.get<Model>(doorA).opacity = 0.1f;
  engine.get<Model>(named(engine, a, "Handle")).opacity = 0.3f;
  serializer.revertInstance(a);
  CHECK_NEAR(opacity(engine, doorA), 0.5f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, a, "Handle")), 1.0f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, a, "Wall")), 1.0f, 1e-5f);
  CHECK(serializer.instanceOverrides(a).empty());

  // Unpack on the nested root: its entities become plain, the house keeps going without it
  const Entity b = serializer.instantiate(files.house)[0];
  const Entity doorB = named(engine, b, "Door"), handleB = named(engine, b, "Handle");
  serializer.unpackInstance(doorB);
  CHECK_EQ(serializer.instanceRoot(doorB), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(handleB), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(named(engine, b, "Wall")), b);
  CHECK(engine.getEntityManager().isAlive(handleB));
  CHECK_EQ(roots(engine).size(), size_t(3)); // a, a's door, b
  editFile(files.door, [](json &file) { file["entities"][1]["components"]["Model"]["opacity"] = 0.4; });
  serializer.refreshPrefabs();
  CHECK_NEAR(opacity(engine, named(engine, a, "Handle")), 0.4f, 1e-5f);
  CHECK_NEAR(opacity(engine, handleB), 1.0f, 1e-5f); // no longer follows

  // Unpack on the outer root: its own parts become plain; the door instance stays linked to its file, on its own
  const Entity c = serializer.instantiate(files.house)[0];
  const Entity doorC = named(engine, c, "Door");
  serializer.unpackInstance(c);
  CHECK_EQ(serializer.instanceRoot(c), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(named(engine, c, "Wall")), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(doorC), doorC);
  CHECK_EQ(serializer.enclosingInstance(doorC), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(named(engine, c, "Handle")), doorC);
  editFile(files.door, [](json &file) { file["entities"][1]["components"]["Model"]["opacity"] = 0.15; });
  serializer.refreshPrefabs();
  CHECK_NEAR(opacity(engine, named(engine, c, "Handle")), 0.15f, 1e-5f);
  CHECK_NEAR(opacity(engine, doorC), 0.5f, 1e-5f); // what the house had set stays with it: it is its own now
}

TEST_CASE(nested_prefab_cycles_are_refused) {
  // Files that contain themselves, directly or through another: not placed, and no endless recursion
  const size_t baseline = engine.getEntityManager().entities().size();
  CHECK(engine.getSceneSerializer().instantiate(kCycleSelf).empty());
  CHECK(engine.getSceneSerializer().instantiate(kCycleA).empty());
  CHECK_EQ(engine.getEntityManager().entities().size(), baseline);

  // Saving one is refused: a house inside the house
  const Files files = makeHouse(engine, "nested_cycle");
  auto &serializer = engine.getSceneSerializer();
  const Entity a = serializer.instantiate(files.house)[0];
  const Entity inner = serializer.instantiate(files.house)[0];
  CHECK(engine.entity(inner).setParent(engine.entity(named(engine, a, "Wall"))));
  const std::string before = readText(files.house);
  CHECK(!serializer.applyInstance(a));
  CHECK(!serializer.savePrefab(a, files.house));
  CHECK_EQ(readText(files.house), before);

  // ...and through another prefab: the door holding a house, which holds the door
  const Entity top = serializer.instantiate(files.house)[0];
  const Entity door = named(engine, top, "Door");
  const Entity extra = serializer.instantiate(files.house)[0];
  CHECK(engine.entity(extra).setParent(engine.entity(door)));
  const std::string doorBefore = readText(files.door);
  CHECK(!serializer.applyInstance(door));
  CHECK_EQ(readText(files.door), doorBefore);
  // A new file is fine: nothing in it nests itself
  CHECK(serializer.savePrefab(door, files.dir + "/other.json"));
}

TEST_CASE(nested_prefab_fixture_files_and_a_missing_inner_file) {
  auto &serializer = engine.getSceneSerializer();
  // street.json (hand written): a lamp with the street's override, and a prefab that does not exist
  const auto placed = serializer.instantiate(kStreet);
  CHECK_EQ(placed.size(), size_t(4)); // Street, Lamp, Bulb and the one standing for the missing prefab
  const Entity street = placed[0];
  const Entity lamp = named(engine, street, "Lamp");
  CHECK(lamp != -1);
  CHECK_NEAR(opacity(engine, lamp), 0.4f, 1e-5f);
  CHECK(named(engine, street, "Bulb") != -1);
  CHECK_NEAR(engine.get<Transform>(lamp).position.x, 3.0f, 1e-3f);
  CHECK(serializer.instanceOverrides(street).empty()); // nothing to compare for the missing one
  CHECK_EQ(serializer.instanceOverrides(lamp).size(), size_t(0));
  Entity missing = -1;
  for (Entity entity : roots(engine))
    if (!serializer.prefabFileExists(entity))
      missing = entity;
  CHECK(missing != -1);
  CHECK_EQ(serializer.enclosingInstance(missing), street);

  // Saving the street as a prefab keeps the lamp as a reference and the missing one as it is
  const std::string copy = testing::tempDir("nested_street") + "/street_copy.json";
  CHECK(serializer.savePrefab(street, copy));
  const json file = readJson(copy);
  CHECK_EQ(file["entities"].size(), size_t(3));
  CHECK_NEAR(file["entities"][1]["components"]["PrefabInstance"]["overrides"][0]["value"].get<float>(), 0.4f, 1e-5f);
}

namespace {
// A house instance with a Wreath hung on its door's handle and a Lamp prefab under the door itself, applied to
// house.json. Returns the instance.
Entity decorate(Engine &engine, const Files &files) {
  auto &serializer = engine.getSceneSerializer();
  GameEntity lamp = engine.create("Lamp", Desc("box"));
  GameEntity bulb = engine.create("Bulb", Desc("sphere").at(0, 0.5f, 0));
  CHECK(bulb.setParent(lamp));
  CHECK(serializer.applyInstance(lamp.id(), files.dir + "/lamp.json"));
  lamp.destroy();

  const Entity house = serializer.instantiate(files.house)[0];
  GameEntity wreath = engine.create("Wreath", Desc("sphere").at(2, 1, 0.5f));
  GameEntity ribbon = engine.create("Ribbon", Desc("box").at(2, 0.5f, 0.5f));
  CHECK(ribbon.setParent(wreath));
  CHECK(wreath.setParent(engine.entity(named(engine, house, "Handle"))));
  const Entity placed = serializer.instantiate(files.dir + "/lamp.json")[0];
  engine.get<Transform>(placed).position = glm::vec3(2, 0, 1);
  CHECK(engine.entity(placed).setParent(engine.entity(named(engine, house, "Door"))));
  CHECK(serializer.applyInstance(house));
  return house;
}

// What decorate() added is there, where it was put, and part of the house
void checkDecorated(Engine &engine, Entity house) {
  auto &serializer = engine.getSceneSerializer();
  const Entity wreath = named(engine, house, "Wreath"), ribbon = named(engine, house, "Ribbon");
  const Entity lamp = named(engine, house, "Lamp"), bulb = named(engine, house, "Bulb");
  CHECK(wreath != -1);
  CHECK(ribbon != -1);
  CHECK(lamp != -1);
  CHECK(bulb != -1);
  CHECK_EQ(engine.entity(wreath).parent().id(), named(engine, house, "Handle"));
  CHECK_EQ(engine.entity(ribbon).parent().id(), wreath);
  CHECK_EQ(engine.entity(lamp).parent().id(), named(engine, house, "Door"));
  CHECK_EQ(serializer.instanceRoot(wreath), house);
  CHECK_EQ(serializer.instanceRoot(ribbon), house);
  CHECK_EQ(serializer.enclosingInstance(lamp), house);
  CHECK_EQ(serializer.instanceRoot(bulb), lamp);
  const glm::vec3 at = engine.get<Transform>(wreath).position - engine.get<Transform>(house).position;
  CHECK_NEAR(at.x, 2.0f, 1e-3f);
  CHECK_NEAR(at.y, 1.0f, 1e-3f);
  CHECK_NEAR(at.z, 0.5f, 1e-3f);
  CHECK(serializer.instanceOverrides(house).empty());
  CHECK(serializer.instanceOverrides(named(engine, house, "Door")).empty()); // the door's file knows nothing of them
  CHECK(serializer.instanceOverrides(lamp).empty());
}

size_t count(Engine &engine) { return engine.getEntityManager().entities().size(); }
} // namespace

TEST_CASE(nested_prefab_keeps_what_the_outer_one_adds_inside_it) {
  const Files files = makeHouse(engine, "nested_added");
  auto &serializer = engine.getSceneSerializer();
  const std::string doorFile = readText(files.door);
  const Entity plain = serializer.instantiate(files.house)[0];
  const Entity house = decorate(engine, files);
  CHECK_EQ(readText(files.door), doorFile);
  checkDecorated(engine, house);
  checkDecorated(engine, plain); // the instance that was there follows

  // In the file: entries of their own, the wreath named under the door's handle by its key
  const json file = readJson(files.house);
  CHECK_EQ(file["entities"].size(), size_t(6)); // House, Wall, the door, Wreath, Ribbon and the lamp
  const std::string door = std::to_string(nestedEntry(file));
  bool found = false;
  for (const json &entry : file["entities"])
    if (entry.value("name", "") == "Wreath") {
      found = true;
      CHECK_EQ(entry["components"]["Parent"]["parent"].get<std::string>(), door + ".1");
    }
  CHECK(found);

  // A new one has them, and applying it again changes nothing
  const size_t before = count(engine);
  const auto placed = serializer.instantiate(files.house);
  CHECK_EQ(placed.size(), size_t(8));
  CHECK_EQ(count(engine), before + 8);
  checkDecorated(engine, placed[0]);
  const std::string houseFile = readText(files.house);
  CHECK(serializer.applyInstance(placed[0]));
  CHECK_EQ(readText(files.house), houseFile);
  checkDecorated(engine, placed[0]);
  const Entity moved = engine.spawn(files.house, glm::vec3(10, 0, 0)).id();
  CHECK_NEAR(engine.get<Transform>(named(engine, moved, "Ribbon")).position.x, 12.0f, 1e-3f);

  // Changed, removed and put back like any other part
  engine.get<Model>(named(engine, moved, "Wreath")).opacity = 0.3f;
  engine.entity(named(engine, moved, "Lamp")).destroy();
  CHECK_EQ(serializer.instanceOverrides(moved).size(), size_t(3)); // the opacity, the lamp and its bulb
  serializer.revertInstance(moved);
  checkDecorated(engine, moved);
}

TEST_CASE(nested_prefab_additions_survive_a_scene_and_a_third_level) {
  const Files files = makeHouse(engine, "nested_added_scene");
  auto &serializer = engine.getSceneSerializer();
  decorate(engine, files);
  // A street holding the house, which adds a bow to the wreath, deep inside
  const Entity house = serializer.instantiate(files.house)[0];
  GameEntity street = engine.create("Street", Desc("box"));
  CHECK(engine.entity(house).setParent(street));
  GameEntity bow = engine.create("Bow", Desc("box").at(2, 1, 1));
  CHECK(bow.setParent(engine.entity(named(engine, house, "Wreath"))));
  GameEntity stop = engine.create("Stopper", Desc("box").at(2, 0, 2));
  CHECK(stop.setParent(engine.entity(named(engine, house, "Handle"))));
  const std::string streetPath = files.dir + "/street.json";
  CHECK(serializer.applyInstance(street.id(), streetPath));
  CHECK_EQ(readJson(streetPath)["entities"].size(), size_t(4)); // Street, the house, Bow and Stopper

  const auto check = [&engine](Entity top) {
    auto &serializer = engine.getSceneSerializer();
    const Entity house = named(engine, top, "House");
    checkDecorated(engine, house);
    const Entity bow = named(engine, top, "Bow"), stopper = named(engine, top, "Stopper");
    CHECK(bow != -1);
    CHECK(stopper != -1);
    CHECK_EQ(engine.entity(bow).parent().id(), named(engine, top, "Wreath"));
    CHECK_EQ(engine.entity(stopper).parent().id(), named(engine, top, "Handle"));
    CHECK_EQ(serializer.instanceRoot(bow), top);
    CHECK_EQ(serializer.instanceRoot(stopper), top);
    CHECK(serializer.instanceOverrides(top).empty());
  };
  check(street.id());
  const auto placed = serializer.instantiate(streetPath);
  CHECK_EQ(placed.size(), size_t(11));
  check(placed[0]);

  // Applied to its own file, the house does not take what the street adds inside it
  const std::string houseFile = readText(files.house);
  CHECK(serializer.applyInstance(named(engine, placed[0], "House")));
  CHECK_EQ(readText(files.house), houseFile);
  check(placed[0]);
  check(street.id());

  // Saved with the scene and loaded again: the same entities, with nothing overridden
  const size_t before = count(engine);
  CHECK(testing::saveWholeScene(engine, files.scene));
  engine.loadScene(files.scene);
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine, before, check, streetPath]() {
    CHECK_EQ(count(engine), before);
    int streets = 0;
    for (Entity root : engine.getSceneSerializer().instancesOf(streetPath)) {
      check(root);
      ++streets;
    }
    CHECK_EQ(streets, 2);
  });
}

TEST_CASE(nested_prefab_applied_alone_leaves_the_outer_ones_additions) {
  const Files files = makeHouse(engine, "nested_added_inner");
  auto &serializer = engine.getSceneSerializer();
  const Entity house = decorate(engine, files);
  const Entity other = serializer.instantiate(files.house)[0];
  const std::string houseFile = readText(files.house);
  const Entity door = named(engine, house, "Door");
  // A lock under the handle, and a knob beside it: new in the door, so written to its file, after what it had
  GameEntity lock = engine.create("Lock", Desc("box").at(2, 1, 0));
  CHECK(lock.setParent(engine.entity(named(engine, house, "Handle"))));
  GameEntity knob = engine.create("Knob", Desc("box").at(2, 2, 0));
  CHECK(knob.setParent(engine.entity(door)));
  CHECK(serializer.applyInstance(door));
  const json doorFile = readJson(files.door);
  CHECK_EQ(doorFile["entities"].size(), size_t(4)); // Door, Handle, Knob, Lock: neither wreath nor lamp
  CHECK_EQ(doorFile["entities"][1]["name"].get<std::string>(), std::string("Handle"));
  CHECK_EQ(readText(files.house), houseFile);
  for (Entity root : {house, other}) {
    checkDecorated(engine, root);
    CHECK_EQ(serializer.instanceRoot(named(engine, root, "Lock")), named(engine, root, "Door"));
  }

  // The door loses its handle: the wreath hangs from the door, in the instances there are and in a new one
  editFile(files.door, [](json &file) {
    json kept = json::array();
    kept.push_back(file["entities"][0]);
    file["entities"] = kept;
  });
  CHECK_EQ(serializer.refreshPrefabs(), size_t(2));
  for (Entity root : {house, other, serializer.instantiate(files.house)[0]}) {
    CHECK_EQ(named(engine, root, "Handle"), Entity(-1));
    CHECK(named(engine, root, "Wreath") != -1);
    CHECK_EQ(engine.entity(named(engine, root, "Wreath")).parent().id(), named(engine, root, "Door"));
    CHECK(serializer.instanceOverrides(root).empty());
  }

  // Unpacked, the door is no prefab, and what the house added to it is still the house's
  serializer.unpackInstance(door);
  CHECK_EQ(serializer.instanceRoot(named(engine, house, "Wreath")), house);
  serializer.unpackInstance(other);
  CHECK_EQ(serializer.instanceRoot(named(engine, other, "Wreath")), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(named(engine, other, "Bulb")), named(engine, other, "Lamp"));
}

TEST_CASE(nested_prefab_additions_without_the_inner_file_and_in_a_copy) {
  const Files files = makeHouse(engine, "nested_added_missing");
  auto &serializer = engine.getSceneSerializer();
  const Entity house = decorate(engine, files);

  // The door copied on its own: what the house added comes with it, as plain entities, and it stands alone
  const auto pasted = serializer.pasteFromJson(serializer.copyToJson(named(engine, house, "Door")));
  CHECK_EQ(pasted.size(), size_t(6)); // Door, Handle, Wreath, Ribbon, Lamp, Bulb
  CHECK(engine.entity(pasted[0]).setParent(engine.entity(house)));
  CHECK_EQ(serializer.enclosingInstance(pasted[0]), Entity(-1));
  CHECK_EQ(serializer.instanceRoot(named(engine, pasted[0], "Handle")), pasted[0]);
  CHECK_EQ(serializer.instanceRoot(named(engine, pasted[0], "Wreath")), Entity(-1));
  CHECK(serializer.instanceOverrides(house).empty()); // a second door in the house is not mistaken for its own
  engine.entity(pasted[0]).destroy();

  // The door's file is gone: a new house still has the wreath, on what stands for the door
  const std::string doorFile = readText(files.door);
  std::filesystem::remove(files.door);
  serializer.restorePrefabFile(files.door, std::nullopt);
  const Entity broken = serializer.instantiate(files.house)[0];
  CHECK(named(engine, broken, "Wreath") != -1);
  CHECK(named(engine, broken, "Lamp") != -1);
  CHECK_EQ(serializer.instanceRoot(named(engine, broken, "Wreath")), broken);
  CHECK_EQ(engine.entity(named(engine, house, "Wreath")).parent().id(), named(engine, house, "Handle")); // as it was

  // It comes back: the handle does too, with the wreath on it again
  std::ofstream(files.door, std::ios::binary) << doorFile;
  CHECK(serializer.refreshPrefabs() >= size_t(1));
  checkDecorated(engine, broken);
  checkDecorated(engine, house);
}

TEST_CASE(nested_prefab_saved_over_its_own_file_is_applied) {
  const Files files = makeHouse(engine, "nested_added_replace");
  auto &serializer = engine.getSceneSerializer();
  const Entity house = decorate(engine, files);
  const std::string houseFile = readText(files.house);
  const Entity door = named(engine, house, "Door");
  // The file's entities, each with its parent and its place from it (where it was in the world does not matter)
  const auto outline = [](const std::string &path) {
    std::string text;
    const json file = readJson(path); // by name: a loop over part of a temporary outlives it
    for (const json &entry : file["entities"])
      text += entry.value("name", "?") + entry["components"].value("Parent", json()).dump() + "\n";
    return text;
  };
  const std::string doorFile = outline(files.door);

  // Over its own file, the door leaves the house's additions out, by either way, and stays part of the house
  engine.get<Model>(door).opacity = 1.0f; // what the door file has
  CHECK(serializer.savePrefab(door, files.door));
  CHECK_EQ(outline(files.door), doorFile);
  serializer.refreshPrefabs();
  CHECK(serializer.applyInstance(door, files.door));
  CHECK_EQ(outline(files.door), doorFile);
  CHECK_EQ(serializer.enclosingInstance(door), house);
  serializer.revertInstance(house);
  checkDecorated(engine, house);

  // To another file it is a copy of all there is
  CHECK(serializer.savePrefab(door, files.dir + "/copy.json"));
  CHECK_EQ(readJson(files.dir + "/copy.json")["entities"].size(), size_t(5)); // Door, Handle, Wreath, Ribbon, the lamp

  // The house over its own file keeps the order the prefabs that hold it count on, also with something new before
  const Entity again = serializer.instantiate(files.house)[0];
  CHECK(serializer.savePrefab(again, files.house));
  CHECK_EQ(readText(files.house), houseFile);
  GameEntity nail = engine.create("Nail", Desc("box"));
  CHECK(nail.setParent(engine.entity(named(engine, again, "Wall"))));
  CHECK(serializer.applyInstance(again, files.house));
  const json before = json::parse(houseFile), after = readJson(files.house);
  CHECK_EQ(after["entities"].size(), before["entities"].size() + 1);
  for (size_t i = 0; i < before["entities"].size(); ++i)
    CHECK_EQ(after["entities"][i].value("name", ""), before["entities"][i].value("name", ""));
  checkDecorated(engine, again);
}

TEST_CASE(nested_prefab_additions_copied_removed_reverted_and_undone) {
  auto files = std::make_shared<Files>(makeHouse(engine, "nested_added_edit"));
  auto house = std::make_shared<Entity>(-1);
  auto other = std::make_shared<Entity>(-1);
  auto houseFile = std::make_shared<std::string>();
  steps.step(1, [&engine, files, house, other, houseFile]() {
    auto &serializer = engine.getSceneSerializer();
    *house = decorate(engine, *files);
    *other = serializer.instantiate(files->house)[0];
    *houseFile = readText(files->house);

    // The whole house copied: another house, the same in everything
    const auto pasted = serializer.pasteFromJson(serializer.copyToJson(*house));
    CHECK_EQ(pasted.size(), size_t(8));
    checkDecorated(engine, pasted[0]);
    engine.entity(pasted[0]).destroy();

    // Revert on the door leaves the house's additions, and what the scene changed in them
    engine.get<Model>(named(engine, *house, "Wreath")).opacity = 0.3f;
    engine.get<Model>(named(engine, *house, "Handle")).opacity = 0.3f;
    serializer.revertInstance(named(engine, *house, "Door"));
    CHECK_NEAR(opacity(engine, named(engine, *house, "Handle")), 1.0f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, *house, "Wreath")), 0.3f, 1e-5f);
    serializer.revertInstance(*house);
    checkDecorated(engine, *house);

    // Taken off one house and applied: off the others too
    engine.editing().beginCheckpoint();
    engine.entity(named(engine, *house, "Wreath")).destroy();
    CHECK(serializer.applyInstance(*house));
    engine.editing().endCheckpoint();
    CHECK_EQ(named(engine, *other, "Wreath"), Entity(-1));
    CHECK_EQ(named(engine, *other, "Ribbon"), Entity(-1));
    CHECK(named(engine, *other, "Lamp") != -1);
    engine.editing().undo();
  });
  steps.step(2, [&engine, files, house, other, houseFile]() {
    CHECK_EQ(readText(files->house), *houseFile);
    checkDecorated(engine, *house);
    checkDecorated(engine, *other);
    engine.editing().redo();
  });
  steps.step(2, [&engine, files, house, other, houseFile]() {
    CHECK(readText(files->house) != *houseFile);
    CHECK_EQ(named(engine, *other, "Wreath"), Entity(-1));
    CHECK(engine.getSceneSerializer().instanceOverrides(*other).empty());
  });
}

TEST_CASE(nested_prefab_additions_in_a_scene_saved_without_the_inner_file) {
  const Files files = makeHouse(engine, "nested_added_scene_missing");
  decorate(engine, files);
  const std::string doorFile = readText(files.door);
  std::filesystem::remove(files.door);
  engine.getSceneSerializer().restorePrefabFile(files.door, std::nullopt);
  engine.getSceneSerializer().instantiate(files.house); // a second one, made without the door
  CHECK(testing::saveWholeScene(engine, files.scene));
  std::ofstream(files.door, std::ios::binary) << doorFile;
  engine.loadScene(files.scene);
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine, files]() {
    const auto houses = engine.getSceneSerializer().instancesOf(files.house);
    CHECK_EQ(houses.size(), size_t(2));
    for (Entity house : houses)
      checkDecorated(engine, house);
  });
}

TEST_CASE(nested_prefab_odd_parents_in_a_file_do_no_harm) {
  const Files files = makeHouse(engine, "nested_odd");
  decorate(engine, files);
  auto &serializer = engine.getSceneSerializer();
  const json good = readJson(files.house);
  const std::vector<json> odd = {json("x"),     json(""),     json("2."),     json(".1"),
                                 json("2.99"),  json("99.1"), json("2..1"),   json("-2.1"),
                                 json(nullptr), json(2.5),    json::object(), json("99999999999999999999999.1")};
  int number = 0;
  for (const json &parent : odd) {
    json file = good;
    for (json &entry : file["entities"])
      if (entry.value("name", "") == "Wreath")
        entry["components"]["Parent"]["parent"] = parent;
    const std::string path = files.dir + "/odd" + std::to_string(number++) + ".json";
    std::ofstream(path) << file.dump();
    const auto placed = serializer.instantiate(path);
    CHECK(!placed.empty());
    if (!placed.empty()) {
      serializer.instanceOverrides(placed[0]);
      CHECK(serializer.savePrefab(placed[0], files.dir + "/odd_copy.json"));
    }
  }
}

namespace {
// The number an entity of a prefab file has; -1 if no entity has that name
int partOf(const json &file, const std::string &name) {
  for (const json &entry : file["entities"])
    if (entry.value("name", "") == name)
      return entry.value("part", -1);
  return -1;
}

// A door with a Knob and a Bolt after its Handle, held by a house that paints the Bolt and hangs a Tag on the Knob.
// Returns an instance of the house.
Entity makeLockedHouse(Engine &engine, const Files &files) {
  auto &serializer = engine.getSceneSerializer();
  const Entity door = serializer.instantiate(files.door)[0];
  for (const char *name : {"Knob", "Bolt"}) {
    GameEntity part = engine.create(name, Desc("box").at(0, 2, 0));
    CHECK(part.setParent(engine.entity(door)));
  }
  CHECK(serializer.applyInstance(door));
  engine.entity(door).destroy();
  const Entity house = serializer.instantiate(files.house)[0];
  engine.get<Model>(named(engine, house, "Bolt")).opacity = 0.4f;
  GameEntity tag = engine.create("Tag", Desc("box").at(2, 2, 0));
  CHECK(tag.setParent(engine.entity(named(engine, house, "Knob"))));
  CHECK(serializer.applyInstance(house));
  return house;
}
} // namespace

TEST_CASE(nested_prefab_keeps_its_changes_on_the_right_entity_when_one_is_removed) {
  const Files files = makeHouse(engine, "nested_numbers");
  auto &serializer = engine.getSceneSerializer();
  const Entity house = makeLockedHouse(engine, files);
  const json before = readJson(files.door);
  CHECK_EQ(partOf(before, "Door"), 0);
  CHECK_EQ(partOf(before, "Handle"), 1);
  CHECK_EQ(partOf(before, "Knob"), 2);
  CHECK_EQ(partOf(before, "Bolt"), 3);
  // The scene changes something of its own in a second house
  const Entity other = serializer.instantiate(files.house)[0];
  engine.get<Model>(named(engine, other, "Handle")).opacity = 0.2f;
  const std::string houseFile = readText(files.house);

  // The Knob, in the middle, goes: the Bolt after it is still the Bolt, for the house's change and for the scene
  const Entity door = serializer.instantiate(files.door)[0];
  engine.entity(named(engine, door, "Knob")).destroy();
  CHECK(serializer.applyInstance(door));
  const json after = readJson(files.door);
  CHECK_EQ(after["entities"].size(), size_t(3));
  CHECK_EQ(partOf(after, "Bolt"), 3);
  CHECK_EQ(readText(files.house), houseFile);
  for (Entity root : {house, other, serializer.instantiate(files.house)[0]}) {
    CHECK_EQ(named(engine, root, "Knob"), Entity(-1));
    CHECK_NEAR(opacity(engine, named(engine, root, "Bolt")), 0.4f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, root, "Handle")), root == other ? 0.2f : 1.0f, 1e-5f);
    CHECK_EQ(engine.entity(named(engine, root, "Tag")).parent().id(), named(engine, root, "Door"));
    CHECK_EQ(serializer.instanceOverrides(root).size(), size_t(root == other ? 1 : 0));
  }

  // The last one goes, and something new comes: it does not get the number, so not the house's paint either
  engine.entity(named(engine, door, "Bolt")).destroy();
  CHECK(serializer.applyInstance(door));
  CHECK_EQ(readJson(files.door).value("nextPart", 0), 4);
  GameEntity chain = engine.create("Chain", Desc("box"));
  CHECK(chain.setParent(engine.entity(door)));
  CHECK(serializer.applyInstance(door));
  CHECK_EQ(partOf(readJson(files.door), "Chain"), 4);
  CHECK(!readJson(files.door).contains("nextPart")); // the numbers in use say it again
  CHECK_NEAR(opacity(engine, named(engine, house, "Chain")), 1.0f, 1e-5f);
}

TEST_CASE(nested_prefab_files_without_numbers_mean_the_same) {
  const Files files = makeHouse(engine, "nested_old");
  makeLockedHouse(engine, files);
  auto &serializer = engine.getSceneSerializer();
  const auto older = [](json &file) {
    for (json &entry : file["entities"])
      entry.erase("part");
  };
  editFile(files.door, older);
  editFile(files.house, older);
  serializer.refreshPrefabs();
  const Entity house = serializer.instantiate(files.house)[0];
  CHECK(serializer.instanceOverrides(house).empty());
  CHECK_NEAR(opacity(engine, named(engine, house, "Bolt")), 0.4f, 1e-5f);
  CHECK_EQ(engine.entity(named(engine, house, "Tag")).parent().id(), named(engine, house, "Knob"));

  // An entity written in by hand gets a number none has had, wherever it is in the list
  CHECK(serializer.applyInstance(serializer.instantiate(files.door)[0]));
  editFile(files.door, [](json &file) {
    json latch = file["entities"][1];
    latch["name"] = "Latch";
    latch.erase("part");
    file["entities"].insert(file["entities"].begin() + 1, latch);
    json twin = latch;
    twin["name"] = "Twin"; // and so does one with a number that is taken
    twin["part"] = 3;
    file["entities"].push_back(twin);
  });
  serializer.refreshPrefabs();
  CHECK(named(engine, house, "Latch") != -1);
  CHECK(named(engine, house, "Twin") != -1);
  CHECK_NEAR(opacity(engine, named(engine, house, "Bolt")), 0.4f, 1e-5f);
  CHECK_NEAR(opacity(engine, named(engine, house, "Latch")), 1.0f, 1e-5f);
  CHECK_EQ(engine.entity(named(engine, house, "Tag")).parent().id(), named(engine, house, "Knob"));
  CHECK(serializer.instanceOverrides(house).empty());
}

TEST_CASE(nested_prefab_applied_without_the_inner_file_keeps_the_link) {
  const Files files = makeHouse(engine, "nested_apply_missing");
  auto &serializer = engine.getSceneSerializer();
  const Entity house = decorate(engine, files);
  const std::string doorFile = readText(files.door);
  const auto linkOf = [&files]() {
    const json file = readJson(files.house);
    return file["entities"][nestedEntry(file)]["components"]["PrefabInstance"];
  };
  const json link = linkOf();
  std::filesystem::remove(files.door);
  serializer.restorePrefabFile(files.door, std::nullopt);

  engine.get<Model>(named(engine, house, "Wall")).opacity = 0.6f;
  CHECK(serializer.applyInstance(house));
  CHECK_EQ(readJson(files.house)["entities"].size(), size_t(6));
  CHECK_EQ(linkOf(), link); // the door's entry, with what the house changes in it

  std::ofstream(files.door, std::ios::binary) << doorFile;
  serializer.refreshPrefabs();
  const Entity fresh = serializer.instantiate(files.house)[0];
  for (Entity root : {house, fresh}) {
    checkDecorated(engine, root);
    CHECK_NEAR(opacity(engine, named(engine, root, "Door")), 0.5f, 1e-5f);
    CHECK_NEAR(opacity(engine, named(engine, root, "Wall")), 0.6f, 1e-5f);
  }
}

TEST_CASE(nested_prefab_parts_moved_across_an_instance_stay_their_files) {
  const Files files = makeHouse(engine, "nested_moved");
  auto house = std::make_shared<Entity>(-1);
  auto &serializer = engine.getSceneSerializer();
  *house = serializer.instantiate(files.house)[0];
  // As it is after a scene is loaded: the owners are not in the file
  CHECK(testing::saveWholeScene(engine, files.scene));
  engine.loadScene(files.scene);
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine, files, house]() {
    auto &serializer = engine.getSceneSerializer();
    *house = serializer.instancesOf(files.house).at(0);
    const Entity wall = named(engine, *house, "Wall"), door = named(engine, *house, "Door");
    const std::string doorFile = readText(files.door);
    // A script puts the house's wall under the door's handle: still the house's, and never the door's
    CHECK(engine.entity(wall).setParent(engine.entity(named(engine, *house, "Handle"))));
    CHECK_EQ(serializer.instanceRoot(wall), *house);
    CHECK(serializer.instanceOverrides(door).empty());
    CHECK(serializer.applyInstance(door));
    CHECK_EQ(readJson(files.door)["entities"].size(), size_t(2));
    CHECK(serializer.applyInstance(*house));
    const Entity fresh = serializer.instantiate(files.house)[0];
    CHECK_EQ(engine.entity(named(engine, fresh, "Wall")).parent().id(), named(engine, fresh, "Handle"));
    CHECK_NEAR(engine.get<Transform>(named(engine, fresh, "Wall")).position.z, 3.0f, 1e-3f);
    CHECK(serializer.instanceOverrides(fresh).empty());
    // The scene keeps saying whose it is
    CHECK(testing::saveWholeScene(engine, files.scene));
    engine.loadScene(files.scene);
  });
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load again", 300);
  steps.step(1, [&engine, files]() {
    auto &serializer = engine.getSceneSerializer();
    const auto houses = serializer.instancesOf(files.house);
    CHECK_EQ(houses.size(), size_t(2));
    for (Entity root : houses) {
      CHECK_EQ(serializer.instanceRoot(named(engine, root, "Wall")), root);
      CHECK(serializer.instanceOverrides(root).empty());
    }
  });
}

TEST_CASE(nested_prefab_entity_added_by_hand_keeps_its_number) {
  const Files files = makeHouse(engine, "nested_hand");
  auto &serializer = engine.getSceneSerializer();
  editFile(files.house, [](json &file) {
    json shed;
    for (const json &entry : file["entities"])
      if (entry.value("name", "") == "Wall")
        shed = entry;
    shed["name"] = "Shed";
    shed.erase("part");
    file["entities"].insert(file["entities"].begin() + 1, shed);
    for (json &entry : file["entities"]) // the root is still the first
      CHECK(!entry["components"].contains("Parent") || entry["components"]["Parent"]["parent"] == 0);
  });
  const Entity house = serializer.instantiate(files.house)[0];
  const Entity shed = named(engine, house, "Shed");
  CHECK(shed != -1);
  engine.get<Model>(shed).opacity = 0.3f;
  const auto same = [&]() {
    CHECK_EQ(named(engine, house, "Shed"), shed); // not another entity in its place
    CHECK_NEAR(opacity(engine, shed), 0.3f, 1e-5f);
    CHECK_EQ(serializer.instanceOverrides(house).size(), size_t(1));
  };
  // The nested file changes, goes away and comes back: the house's file was not touched
  for (const double value : {0.9, 0.8}) {
    editFile(files.door, [&](json &file) { file["entities"][1]["components"]["Model"]["opacity"] = value; });
    CHECK_EQ(serializer.refreshPrefabs(), size_t(1));
    same();
  }
  const std::string doorFile = readText(files.door);
  serializer.restorePrefabFile(files.door, std::nullopt);
  same();
  std::ofstream(files.door, std::ios::binary) << doorFile;
  serializer.refreshPrefabs();
  same();
}

TEST_CASE(nested_prefab_numbers_survive_odd_files_and_saves) {
  const Files files = makeHouse(engine, "nested_odd_numbers");
  auto &serializer = engine.getSceneSerializer();
  const std::string doorFile = readText(files.door);
  const std::vector<json> odd = {json("x"), json(-1), json(1.5), json(nullptr), json(1000000), json(999999), json(0)};
  for (const json &value : odd)
    for (const bool top : {false, true}) {
      std::ofstream(files.door, std::ios::binary) << doorFile;
      editFile(files.door, [&](json &file) { (top ? file["nextPart"] : file["entities"][1]["part"]) = value; });
      const Entity door = serializer.instantiate(files.door)[0], other = serializer.instantiate(files.door)[0];
      CHECK(named(engine, door, "Handle") != -1);
      GameEntity extra = engine.create("Extra", Desc("box"));
      CHECK(extra.setParent(engine.entity(door)));
      CHECK(serializer.applyInstance(door)); // something new still gets a number that works
      CHECK(named(engine, other, "Extra") != -1);
      CHECK(serializer.instanceOverrides(other).empty());
      engine.entity(door).destroy();
      engine.entity(other).destroy();
    }

  // Saved over its own file twice with no look at it in between: what is new does not take the number of what went
  std::ofstream(files.door, std::ios::binary) << doorFile;
  const Entity door = serializer.instantiate(files.door)[0];
  for (const char *name : {"First", "Second"}) {
    GameEntity extra = engine.create(name, Desc("box"));
    CHECK(extra.setParent(engine.entity(door)));
    CHECK(serializer.savePrefab(door, files.door));
    CHECK_EQ(partOf(readJson(files.door), name), std::string(name) == "First" ? 2 : 3);
    extra.destroy();
  }

  // The nested entry made something else by hand: what hung inside it hangs from the root
  decorate(engine, files);
  editFile(files.house, [](json &file) {
    json &entry = file["entities"][nestedEntry(file)];
    entry.erase("part");
    entry["components"].erase("PrefabInstance");
  });
  serializer.refreshPrefabs();
  const Entity house = serializer.instantiate(files.house)[0];
  CHECK_EQ(engine.entity(named(engine, house, "Wreath")).parent().id(), house);
  CHECK(serializer.instanceOverrides(house).empty());
}
