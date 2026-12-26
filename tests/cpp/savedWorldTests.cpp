// The world a save slot keeps by itself (GameSave::collect): the place of entities that are `saved`, the fields scripts
// declare in `saved = {...}`, and the prefabs the game spawned to be saved; through scene loads, streamed areas, rests
// and changes of slot.

#include "components/parent.h"
#include "components/saveId.h"
#include "components/script.h"
#include "components/transform.h"
#include "engine/engine.h"
#include "engine/gameProgress.h"
#include "foundation/config.h"
#include "scripting/scriptSystem.h"
#include "systems/scene/saveData.h"
#include "systems/scene/sceneSerializer.h"
#include "testing.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <sol/sol.hpp>

namespace {
const char *kPrefab = "../tests/fixtures/prefabs/lamp.json";

const char *kScript = R"(
properties = { strength = 10 }
saved = { health = 100, strength = 1, open = false, spot = vec3(1, 2, 3), bag = {}, inner = 0 }
starts = 0
function onStart(self)
  self.seenHealth = self.health
  self.deep = self.inner
end
function onSave(self) self.inner = self.deep end
)";

const char *kGoblin = R"(
saved = { health = 50 }
function onRespawn(self)
  self.returned = (self.returned or 0) + 1
  self.position = self.homePosition
end
)";

struct World {
  std::string folder, scene, other;
};

void write(const std::string &path, const std::string &text) { std::ofstream(path) << text; }

// A scene of its own: a crate and a lever on a lift that are saved, a stone that is not, scripts on a chest and two
// goblins that respawn (one whose script knows it, one with no script)
World makeWorld(const std::string &name) {
  World world;
  world.folder = testing::tempDir("saved_world_" + name);
  world.scene = world.folder + "/scene.json";
  world.other = world.folder + "/other.json";
  write(world.folder + "/chest.lua", kScript);
  write(world.folder + "/goblin.lua", kGoblin);
  write(world.scene, R"({"format": "keep-scene", "version": 2, "entities": [
    {"name": "Crate", "id": "crate", "saved": true, "components": {"Transform": {"position": [1, 0, 0]}}},
    {"name": "Stone", "id": "stone", "components": {"Transform": {"position": [2, 0, 0]}}},
    {"name": "Lift", "id": "lift", "components": {"Transform": {"position": [3, 0, 0]}}},
    {"name": "Lever", "id": "lever", "saved": true, "components": {"Transform": {"position": [3, 1, 0]},
      "Parent": {"parent": 2, "local": {"position": [0, 1, 0]}}}},
    {"name": "Chest", "id": "chest", "components": {"Transform": {"position": [4, 0, 0]}, "Script": {"path": ")" +
                         world.folder + R"(/chest.lua", "properties": {"strength": 25}}}},
    {"name": "Goblin", "id": "goblin", "respawn": true, "saved": true, "components": {"Transform":
      {"position": [5, 0, 0]}, "Script": {"path": ")" +
                         world.folder + R"(/goblin.lua"}}},
    {"name": "Rat", "id": "rat", "respawn": true, "saved": true, "components": {"Transform": {"position": [6, 0, 0]}}}
  ]})");
  write(world.other, R"({"format": "keep-scene", "version": 2, "entities": [
    {"name": "Elsewhere", "components": {"Transform": {}}}]})");
  return world;
}

void load(Engine &engine, testing::Steps &steps, const std::string &path) {
  steps.step(0, [&engine, path] { engine.loadScene(path); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(2, [] {}); // its scripts start
}

std::string nameOf(const std::string &path) { return EngineConfig::relativePath(SceneSerializer::sceneKey(path)); }

sol::object field(Engine &engine, const char *name, const char *key) {
  engine.scripts().lua()["probe"] = engine.find(name);
  return engine.scripts().lua().script(std::string("return probe.") + key);
}

void run(Engine &engine, const char *name, const std::string &code) {
  engine.scripts().lua()["probe"] = engine.find(name);
  engine.scripts().lua().script(code);
}

size_t count(Engine &engine, const char *name) { return engine.findAll(name).size(); }
const float kNear = 1e-3f;
} // namespace

TEST_CASE(saved_world_keeps_the_place_of_what_moved) {
  const World world = makeWorld("place");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK(engine.find("Crate").saved());
    CHECK(!engine.find("Stone").saved());
    CHECK(engine.save().write());
    CHECK(engine.save().slots().kept(nameOf(world.scene), "crate").empty()); // it has not moved
    engine.find("Crate").setPosition({8, 1, 2});
    engine.find("Crate").setRotation({0, 90, 0});
    engine.find("Stone").setPosition({9, 9, 9});
    engine.find("Lift").setPosition({3, 5, 0}); // the lever goes with it, and has not moved on it
  });
  load(engine, steps, world.other);
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK_NEAR(engine.find("Crate").position().x, 8.0f, kNear);
    CHECK_NEAR(engine.find("Crate").rotation().y, 90.0f, kNear);
    CHECK_NEAR(engine.find("Crate").homePosition().x, 1.0f, kNear); // where the scene has it
    CHECK_NEAR(engine.find("Crate").homeRotation().y, 0.0f, kNear);
    CHECK_NEAR(engine.find("Stone").position().x, 2.0f, kNear);
    CHECK_NEAR(engine.find("Lever").position().y, 1.0f, kNear);
    CHECK(engine.save().slots().kept(nameOf(world.scene), "lever").empty());
    engine.find("Lever").setPosition({3, 1, 4}); // on the lift now, 4 aside
    engine.find("Crate").setPosition({1, 0, 0}); // back home, turned as it was
    engine.find("Crate").setRotation({0, 360, 0});
  });
  steps.step(2, [] {});
  load(engine, steps, world.other);
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK(engine.save().slots().kept(nameOf(world.scene), "crate").empty());
    CHECK_NEAR(engine.find("Lever").position().z, 4.0f, kNear);
    engine.find("Lift").setPosition({3, 5, 0});
  });
  steps.step(2, [&engine] {
    CHECK_NEAR(engine.find("Lever").position().y, 6.0f, kNear); // still on it
    CHECK_NEAR(engine.find("Lever").position().z, 4.0f, kNear);
  });
}

TEST_CASE(saved_world_turned_on_while_the_game_runs) {
  const World world = makeWorld("runtime_flag");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK(engine.find("Stone").setSaved(true));
    engine.find("Stone").setPosition({7, 0, 0});
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK_NEAR(engine.find("Stone").position().x, 7.0f, kNear);
    CHECK(engine.find("Stone").saved()); // as it was, though the file does not say so
    engine.find("Stone").setSaved(false);
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] { CHECK_NEAR(engine.find("Stone").position().x, 2.0f, kNear); });
}

TEST_CASE(saved_world_keeps_the_fields_scripts_declare) {
  const World world = makeWorld("fields");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
    CHECK_EQ(field(engine, "Chest", "strength").as<double>(), 25); // the entity's property is what it begins as
    CHECK_NEAR(field(engine, "Chest", "spot").as<glm::vec3>().z, 3.0f, kNear);
    CHECK(engine.save().write());
    CHECK(engine.save().slots().kept(nameOf(world.scene), "chest").empty()); // all as they began
    run(engine, "Chest",
        "probe.health = 35.5; probe.open = true; probe.spot = vec3(4, 5, 6); probe.bag = { 'key', { n = 2, at = vec3(7, 8, 9) } };"
        "probe.deep = 7; probe.unsaved = 1");
  });
  load(engine, steps, world.other);
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK_NEAR(field(engine, "Chest", "health").as<float>(), 35.5f, kNear);
    CHECK_NEAR(field(engine, "Chest", "seenHealth").as<float>(), 35.5f, kNear); // there before onStart
    CHECK_EQ(field(engine, "Chest", "strength").as<double>(), 25);
    CHECK(field(engine, "Chest", "open").as<bool>());
    CHECK_NEAR(field(engine, "Chest", "spot").as<glm::vec3>().x, 4.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "bag[2].n").as<int>(), 2);
    CHECK_NEAR(field(engine, "Chest", "bag[2].at").as<glm::vec3>().y, 8.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "deep").as<int>(), 7); // through onSave
    CHECK(field(engine, "Chest", "unsaved") == sol::lua_nil);
    // What cannot be saved leaves the last value; one of another kind in the file is as if it were not there
    run(engine, "Chest", "probe.health = print; probe.open = 0/0; probe.bag = nil");
    CHECK(engine.save().write());
    nlohmann::json kept = engine.save().slots().kept(nameOf(world.scene), "chest");
    CHECK(kept["fields"]["health"] == 35.5); // the last that could be saved
    CHECK(kept["fields"]["open"] == true);
    CHECK(!kept["fields"].contains("bag"));
    kept["fields"]["health"] = "many";
    engine.save().slots().setKept(nameOf(world.scene), "chest", false, kept);
    engine.find("Chest").setSavedState("state", 1); // the two do not get in each other's way
    // The scene goes without being read again: the file as edited is what comes back
    engine.get<SaveId>(engine.find("Chest").id()).playthrough = -1;
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
    CHECK(engine.find("Chest").savedState("state") == 1);
  });
}

TEST_CASE(saved_world_a_changed_field_autosaves_and_a_moved_thing_does_not) {
  const World world = makeWorld("autosave");
  engine.save().values().setFolder(world.folder);
  const std::string file = world.folder + "/slot_1.json";
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] { engine.find("Crate").setPosition({8, 0, 0}); });
  steps.step(150, [&engine, file] {
    CHECK(!std::filesystem::exists(file));
    run(engine, "Chest", "probe.open = true");
  });
  steps.step(150, [file, world] {
    CHECK(std::filesystem::exists(file));
    std::ifstream stream(file);
    const nlohmann::json kept = nlohmann::json::parse(stream)["scenes"][nameOf(world.scene)]["kept"];
    CHECK(kept["chest"]["fields"]["open"] == true);
    CHECK(kept["crate"]["place"]["position"][0] == 8.0); // and the rest goes along
  });
}

TEST_CASE(saved_world_spawned_prefabs_come_back) {
  const World world = makeWorld("spawned");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  const auto name = std::make_shared<std::string>();
  steps.step(0, [&engine, name] {
    SpawnOptions saved;
    saved.saved = true;
    GameEntity a = engine.spawn(kPrefab, {1, 2, 3}, {0, 45, 0}, saved);
    *name = a.name();
    CHECK(a.saved());
    CHECK(!a.saveId().empty());
    CHECK(a.setSavedState("lit", true));
    CHECK(!engine.spawn(kPrefab, {50, 0, 0}).saved());            // not asked for: gone with the scene
    engine.spawn(kPrefab, {60, 0, 0}, {}, saved).destroy();       // taken: does not come back
    engine.spawn(kPrefab, {70, 0, 0}, {}, saved).setSaved(false); // no longer kept
    a.setPosition({4, 2, 3});
    CHECK(!engine.create("Made", {}).setSaved(true)); // there is no file to make it from again
  });
  load(engine, steps, world.other);
  steps.step(0, [&engine, name] { CHECK_EQ(count(engine, name->c_str()), size_t(0)); });
  for (int round = 0; round < 2; ++round) { // the second time from what the first brought back
    load(engine, steps, world.scene);
    steps.step(0, [&engine, name] {
      CHECK_EQ(count(engine, name->c_str()), size_t(1));
      GameEntity a = engine.find(name->c_str());
      CHECK_NEAR(a.position().x, 4.0f, kNear);
      CHECK_NEAR(a.rotation().y, 45.0f, kNear);
      CHECK(a.isRuntime());
      CHECK(a.savedState("lit") == true);
    });
  }
  steps.step(0, [&engine, name] { engine.find(name->c_str()).destroy(); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] { CHECK_EQ(count(engine, name->c_str()), size_t(0)); });
}

TEST_CASE(saved_world_spawned_before_the_slot_is_picked) {
  const World world = makeWorld("spawned_before");
  load(engine, steps, world.scene);
  const auto name = std::make_shared<std::string>();
  steps.step(0, [&engine, name] {
    SpawnOptions saved;
    saved.saved = true;
    GameEntity a = engine.spawn(kPrefab, {1, 2, 3}, {}, saved);
    *name = a.name();
    CHECK(a.saved());
    CHECK(a.saveId().empty());
    CHECK(engine.save().useSlot(1));
    CHECK(!a.saveId().empty());
    CHECK_EQ(count(engine, name->c_str()), size_t(1));
    engine.find("Crate").setPosition({8, 0, 0}); // the scene that was open is this slot's too
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] {
    CHECK_EQ(count(engine, name->c_str()), size_t(1));
    CHECK_NEAR(engine.find("Crate").position().x, 8.0f, kNear);
  });
}

TEST_CASE(saved_world_a_rest_brings_back_what_respawns) {
  const World world = makeWorld("respawn");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    run(engine, "Goblin", "probe.health = 5");
    for (const char *name : {"Goblin", "Rat", "Crate"})
      engine.find(name).setPosition({20, 0, 0});
    CHECK(engine.save().write());
    CHECK(!engine.save().slots().kept(nameOf(world.scene), "goblin").empty());
    engine.save().respawn();
    CHECK_EQ(field(engine, "Goblin", "returned").as<int>(), 1); // its script did it, with the field as it begins
    CHECK_EQ(field(engine, "Goblin", "health").as<int>(), 50);
    CHECK_NEAR(engine.find("Goblin").position().x, 5.0f, kNear);
    CHECK(engine.save().write());
    const GameProgress &slot = engine.save().slots();
    CHECK(slot.kept(nameOf(world.scene), "goblin").empty());
    CHECK(slot.kept(nameOf(world.scene), "rat").empty()); // still at 20: that is before the rest
    CHECK(!slot.kept(nameOf(world.scene), "crate").empty());
    run(engine, "Goblin", "probe.health = 30"); // and it is hurt again
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK_EQ(field(engine, "Goblin", "health").as<int>(), 30);
    CHECK_NEAR(engine.find("Rat").position().x, 6.0f, kNear);
    CHECK_NEAR(engine.find("Crate").position().x, 20.0f, kNear);
    engine.find("Rat").setPosition({21, 0, 0}); // it came with the scene: kept again
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] { CHECK_NEAR(engine.find("Rat").position().x, 21.0f, kNear); });
}

// The scene that is open when the slot changes is the other playthrough's
TEST_CASE(saved_world_does_not_leak_into_another_slot) {
  const World world = makeWorld("slots");
  const auto name = std::make_shared<std::string>();
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] {
    SpawnOptions saved;
    saved.saved = true;
    *name = engine.spawn(kPrefab, {1, 2, 3}, {}, saved).name();
    engine.find("Crate").setPosition({8, 0, 0});
    run(engine, "Chest", "probe.health = 1");
    CHECK(engine.save().useSlot(2));
    CHECK_EQ(count(engine, name->c_str()), size_t(0));
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] {
    CHECK_EQ(count(engine, name->c_str()), size_t(0));
    CHECK_NEAR(engine.find("Crate").position().x, 1.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
    CHECK(engine.save().useSlot(1));
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] {
    CHECK_EQ(count(engine, name->c_str()), size_t(1));
    CHECK_NEAR(engine.find("Crate").position().x, 8.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 1);
    CHECK(engine.save().slots().deleteSlot(1)); // New Game in the slot that is being played
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, name] {
    CHECK_EQ(count(engine, name->c_str()), size_t(0));
    CHECK_NEAR(engine.find("Crate").position().x, 1.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
  });
}

TEST_CASE(saved_world_nothing_is_kept_without_a_slot) {
  const World world = makeWorld("no_slot");
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    engine.find("Crate").setPosition({8, 0, 0});
    run(engine, "Chest", "probe.health = 1");
    CHECK_NEAR(engine.find("Crate").homePosition().x, 1.0f, kNear);
  });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK_NEAR(engine.find("Crate").position().x, 1.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
    CHECK(engine.save().slots().data()["scenes"].empty());
  });
}

TEST_CASE(saved_world_of_a_streamed_area_goes_and_comes_with_it) {
  const std::string folder = testing::tempDir("saved_world_area");
  const std::string area = folder + "/area.json", hub = folder + "/hub.json", path = folder + "/world.json";
  write(area, R"({"format": "keep-scene", "version": 2, "entities": [
    {"name": "Barrel", "id": "barrel", "saved": true, "components": {"Transform": {"position": [25, 0, 0]}}}]})");
  write(hub,
        R"({"format": "keep-scene", "version": 2, "entities": [{"name": "Hub", "components": {"Transform": {}}}]})");
  write(path, R"({"loadDistance": 15, "unloadDistance": 25, "areas": [{"scene": ")" + area +
                  R"(", "bounds": {"min": [20, -5, -5], "max": [30, 5, 5]}}]})");
  const auto focus = std::make_shared<Entity>(-1);
  const auto name = std::make_shared<std::string>();
  const auto goTo = [&engine, focus](float x) { engine.entity(*focus).setPosition({x, 0, 0}); };
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, hub);
  steps.step(0, [&engine, focus, path, goTo] {
    *focus = engine.create("Focus", {}).id();
    CHECK(engine.streaming().start(path, *focus));
    goTo(18.0f);
  });
  steps.until([&engine] { return engine.find("Barrel").valid(); }, "the area to load", 300);
  steps.step(2, [&engine, name, area, hub, goTo] {
    SpawnOptions saved;
    saved.saved = true;
    GameEntity inside = engine.spawn(kPrefab, {28, 0, 0}, {}, saved); // dropped in the area
    *name = inside.name();
    engine.spawn(kPrefab, {0, 0, 0}, {}, saved); // and in the hub
    CHECK_EQ(engine.save().slots().spawnedIn(nameOf(area)).size(), size_t(1));
    CHECK_EQ(engine.save().slots().spawnedIn(nameOf(hub)).size(), size_t(1));
    engine.find("Barrel").setPosition({22, 0, 1});
    goTo(-50.0f);
  });
  steps.until([&engine] { return !engine.find("Barrel").valid(); }, "the area to unload", 300);
  steps.step(2, [&engine, name, goTo] {
    CHECK_EQ(count(engine, name->c_str()), size_t(1)); // the hub's stays
    goTo(18.0f);
  });
  steps.until([&engine] { return engine.find("Barrel").valid(); }, "the area to load again", 300);
  steps.step(2, [&engine, name, area, hub] {
    CHECK_NEAR(engine.find("Barrel").position().x, 22.0f, kNear);
    CHECK_EQ(count(engine, name->c_str()), size_t(2));
    // Taken from one to the other, it belongs there
    for (GameEntity each : engine.findAll(name->c_str()))
      each.setPosition({0, 0, 1});
    CHECK(engine.save().write());
    CHECK_EQ(engine.save().slots().spawnedIn(nameOf(area)).size(), size_t(0));
    CHECK_EQ(engine.save().slots().spawnedIn(nameOf(hub)).size(), size_t(2));
  });
}

// A saved prefab attached to something of an area is gone with it, and back with it
TEST_CASE(saved_world_spawned_and_attached_belongs_where_its_parent_does) {
  const World world = makeWorld("attached");
  const std::string area = world.folder + "/area.json";
  write(area, R"({"format": "keep-scene", "version": 2, "entities": [
    {"name": "Table", "id": "table", "components": {"Transform": {"position": [25, 0, 0]}}}]})");
  const auto name = std::make_shared<std::string>();
  const auto open = [&engine, &steps](const std::string &path) {
    steps.step(0, [&engine, path] { engine.loadSceneAdditive(path); });
    steps.until([&engine] { return engine.find("Table").valid(); }, "the area", 300);
  };
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  open(area);
  steps.step(2, [&engine, name, area] {
    SpawnOptions saved;
    saved.saved = true;
    GameEntity loot = engine.spawn(kPrefab, {25, 1, 0}, {}, saved);
    *name = loot.name();
    CHECK(loot.setParent(engine.find("Table")));
    CHECK(engine.unloadScene(area));
  });
  steps.until([&engine] { return !engine.find("Table").valid(); }, "the area to close", 300);
  steps.step(0, [&engine, name, area] {
    CHECK_EQ(count(engine, name->c_str()), size_t(0));
    CHECK_EQ(engine.save().slots().spawnedIn(nameOf(area)).size(), size_t(1));
  });
  open(area);
  steps.step(2, [&engine, name] {
    CHECK_EQ(count(engine, name->c_str()), size_t(1));
    CHECK_NEAR(engine.find(name->c_str()).position().x, 25.0f, kNear);
  });
}

TEST_CASE(saved_world_of_the_game_layer_is_read_before_it_goes) {
  const World world = makeWorld("game_layer");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.other);
  steps.step(0, [&engine, world] {
    CHECK(engine.loadGameLayer(world.scene));
    engine.find("Crate").setPosition({8, 0, 0});
    engine.unloadGameLayer();
    CHECK(!engine.find("Crate").valid());
    CHECK(engine.loadGameLayer(world.scene));
    CHECK_NEAR(engine.find("Crate").position().x, 8.0f, kNear);
    engine.find("Crate").setPosition({9, 0, 0});
    CHECK(engine.loadGameLayer(world.scene));
    CHECK_NEAR(engine.find("Crate").position().x, 9.0f, kNear);
  });
}

// A rest is no way into the slot for what is left of another playthrough
TEST_CASE(saved_world_a_rest_after_changing_slots) {
  const World world = makeWorld("rest_other_slot");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    CHECK(engine.save().useSlot(2));
    engine.save().respawn();
    CHECK_EQ(field(engine, "Goblin", "returned").as<int>(), 1); // it is told all the same
    run(engine, "Goblin", "probe.health = 3");
    CHECK(engine.save().write());
    CHECK(engine.save().slots().kept(nameOf(world.scene), "goblin").empty());
  });
}

// onSave may do anything a script can, also what comes back to the slot
TEST_CASE(saved_world_onsave_that_does_much) {
  const World world = makeWorld("onsave");
  write(world.folder + "/goblin.lua", R"(
saved = { health = 50 }
function onSave(self)
  self.times = (self.times or 0) + 1
  save.write()
  save.respawn()
  if self.what == 'destroy' then self:destroy() end
  if self.what == 'spawn' then engine.spawn('../tests/fixtures/prefabs/lamp.json', vec3(1, 1, 1), nil, { saved = true }) end
  if self.what == 'slot' then save.useSlot(3) end
end
)");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  for (const char *what : {"nothing", "spawn", "slot", "destroy"}) {
    load(engine, steps, world.scene);
    steps.step(0, [&engine, what] {
      run(engine, "Goblin", std::string("probe.what = '") + what + "'; probe.times = 0");
      CHECK(engine.save().write());
      if (std::string(what) == "destroy")
        CHECK(!engine.find("Goblin").valid());
      else
        CHECK_EQ(field(engine, "Goblin", "times").as<int>(), 1); // once, however it asks
      CHECK(engine.scripts().getLastError().empty());
    });
  }
}

// A prefab whose file is marked is kept without being asked, and does not double when it comes back
TEST_CASE(saved_world_prefab_marked_in_its_file) {
  const World world = makeWorld("marked_prefab");
  const std::string prefab = world.folder + "/coin.json";
  write(prefab, R"({"format": "keep-scene", "version": 1, "entities": [
    {"name": "Coin", "saved": true, "components": {"Transform": {}}}]})");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine, prefab] { CHECK(!engine.spawn(prefab, {3, 0, 0}).saveId().empty()); });
  for (int round = 0; round < 3; ++round) {
    load(engine, steps, world.scene);
    steps.step(0, [&engine, world] {
      CHECK_EQ(count(engine, "Coin"), size_t(1));
      CHECK_NEAR(engine.find("Coin").position().x, 3.0f, kNear);
      CHECK_EQ(engine.save().slots().spawnedIn(nameOf(world.scene)).size(), size_t(1));
    });
  }
}

TEST_CASE(saved_world_at_play_is_the_slots_and_at_stop_the_editors) {
  const World world = makeWorld("play");
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    engine.find("Crate").setPosition({8, 0, 0});
    CHECK(engine.save().write());
    engine.find("Crate").setPosition({1, 0, 0});
    engine.editing().play();
  });
  steps.step(2, [&engine] {
    CHECK_NEAR(engine.find("Crate").position().x, 8.0f, kNear);
    engine.find("Crate").setPosition({9, 0, 0});
    SpawnOptions saved;
    saved.saved = true;
    engine.spawn(kPrefab, {1, 2, 3}, {}, saved);
    engine.editing().stop();
  });
  steps.step(3, [&engine, world] {
    CHECK_NEAR(engine.find("Crate").position().x, 1.0f, kNear);
    CHECK(engine.save().slots().kept(nameOf(world.scene), "crate")["place"]["position"][0] == 8.0);
    CHECK(engine.save().slots().spawnedIn(nameOf(world.scene)).empty());
  });
}

TEST_CASE(saved_flag_is_written_with_the_scene_and_copied) {
  const World world = makeWorld("flag");
  load(engine, steps, world.scene);
  steps.step(0, [&engine, world] {
    auto &serializer = engine.getSceneSerializer();
    const std::vector<Entity> pasted = serializer.pasteFromJson(serializer.copyToJson(engine.find("Crate").id()));
    CHECK_EQ(pasted.size(), size_t(1));
    CHECK(!pasted.empty() && engine.entity(pasted[0]).saved());
    CHECK(engine.editing().saveScene(world.scene));
    std::ifstream stream(world.scene);
    int saved = 0;
    const nlohmann::json file = nlohmann::json::parse(stream);
    for (const nlohmann::json &entry : file["entities"])
      saved += entry.value("saved", false) ? 1 : 0;
    CHECK(saved >= 4); // the crate, the lever, the goblin and the rat
  });
}

// A slot file that was edited or damaged: what does not make sense is left out, and nothing throws
TEST_CASE(saved_world_reads_a_damaged_slot) {
  const World world = makeWorld("damaged");
  engine.save().values().setFolder(world.folder);
  nlohmann::json slot = {{"format", "keep-save"}, {"version", 1}, {"spawned", "x"}};
  nlohmann::json &kept = slot["scenes"][nameOf(world.scene)]["kept"];
  kept["crate"] = {{"place", {{"position", {1, "a", 3}}, {"rotation", {0, 0, 0}}}}};
  kept["lever"] = {{"place", 5}, {"fields", 7}};
  kept["chest"] = {{"fields", {{"health", nullptr}, {"spot", {{"$vec3", {1, 2}}}}, {"bag", 3}, {"unknown", 1}}}};
  kept["goblin"] = "x";
  kept["spawn-000000001"] = {{"prefab", kPrefab}};
  kept["spawn-000000002"] = {{"prefab", "../nowhere.json"},
                             {"place", {{"position", {1, 2, 3}}, {"rotation", {0, 0, 0}}}}};
  kept["spawn-000000003"] = {{"prefab", 4}};
  write(world.folder + "/slot_1.json", slot.dump());
  steps.step(0, [&engine] { CHECK(engine.save().useSlot(1)); });
  load(engine, steps, world.scene);
  steps.step(0, [&engine] {
    CHECK_NEAR(engine.find("Crate").position().x, 1.0f, kNear);
    CHECK_EQ(field(engine, "Chest", "health").as<double>(), 100);
    CHECK_NEAR(field(engine, "Chest", "spot").as<glm::vec3>().z, 3.0f, kNear);
    CHECK_EQ(count(engine, "Lift"), size_t(1));
    CHECK(engine.save().write());
  });
}
