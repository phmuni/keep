// Grass: its tufts and their file, the brush, what scenes and undo keep, how it goes along with the ground under it,
// and how it is drawn: what is left out, that nothing pops with the distance, and that it bends under who walks there.

#include "components/camera.h"
#include "components/characterController.h"
#include "components/grass.h"
#include "components/grassOnTerrain.h"
#include "components/hidden.h"
#include "components/light.h"
#include "components/navAgent.h"
#include "components/terrain.h"
#include "components/transform.h"
#include "describe.h"
#include "editor/grassBrush.h"
#include "editor/grassTool.h"
#include "editor/terrainBrush.h"
#include "engine/engine.h"
#include "picture.h"
#include "systems/render/renderSystem.h"
#include "systems/scene/sceneSerializer.h"
#include "testing.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

namespace {
using Plant = GrassData::Plant;
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
const glm::vec3 kAll(1000.0f);

std::string tempFile(const std::string &name) {
  static const std::string folder = testing::tempDir("grass");
  return folder + "/" + name;
}

Plant plantAt(const glm::vec3 &at, uint16_t seed = 0) {
  Plant plant;
  plant.at = at;
  plant.seed = seed;
  return plant;
}

std::vector<Plant> all(const GrassData &data) {
  std::vector<Plant> found;
  data.visit(-kAll, kAll, [&](const Plant &plant) { found.push_back(plant); });
  return found;
}

std::optional<grassBrush::Surface> flat(const glm::vec2 &at) {
  return grassBrush::Surface{glm::vec3(at.x, 0.0f, at.y), glm::vec3(0.0f, 1.0f, 0.0f)};
}

// A round field in the middle of the world, as the brush makes it
Entity field(Engine &engine, float radius, float density = 15.0f, float y = 0.0f) {
  const Entity entity = engine.entities().create("Meadow").withTransform(glm::vec3(0.0f)).build();
  Grass &grass = engine.getComponentManager().addInPlace<Grass>(entity);
  grassBrush::Settings settings;
  settings.radius = radius;
  settings.density = density;
  grassBrush::grow(
      grass.edit(), glm::vec3(0.0f, y, 0.0f), settings,
      [y](const glm::vec2 &at) { return grassBrush::Surface{glm::vec3(at.x, y, at.y), glm::vec3(0.0f, 1.0f, 0.0f)}; },
      1000000);
  return entity;
}

void look(Engine &engine, const glm::vec3 &from, const glm::vec3 &target) {
  Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
  camera.lookAt(from, target);
  camera.fov = 60.0f;
  camera.viewDistance = 500.0f;
}

void light(Engine &engine) {
  engine.setWindowSize(640, 360);
  engine.graphics().setSsao(false);
  engine.entities()
      .create("Sun")
      .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
      .withLight(Light::directional(glm::normalize(glm::vec3(0.4f, -0.8f, -0.4f)), glm::vec3(1.0f), 2.0f))
      .build();
}

RenderSystem &renderOf(Engine &engine) { return engine.getSystemManager().getSystem<RenderSystem>(); }

// How different two pictures are: the mean of the pixels' largest difference, and how many are over 24 of 255
struct Difference {
  float mean = 0.0f;
  int many = 0;
};
Difference between(const Picture &a, const Picture &b) {
  Difference difference;
  CHECK(!a.pixels.empty() && a.pixels.size() == b.pixels.size());
  if (a.pixels.empty() || a.pixels.size() != b.pixels.size())
    return difference;
  for (size_t i = 0; i < a.pixels.size(); ++i) {
    const glm::vec3 d = glm::abs(a.pixels[i] - b.pixels[i]);
    const float most = std::max({d.x, d.y, d.z});
    difference.mean += most / static_cast<float>(a.pixels.size());
    difference.many += most > 24.0f ? 1 : 0;
  }
  return difference;
}
} // namespace

// What is planted comes back as it was, wherever it is; and changes touch only what they should
TEST_CASE(grass_data_keeps_each_tuft) {
  GrassData data;
  std::vector<Plant> plants;
  for (int i = 0; i < 300; ++i) {
    Plant plant = plantAt(glm::vec3(i * 0.37f - 55.0f, std::sin(i * 0.7f) * 20.0f, 40.0f - i * 0.29f),
                          static_cast<uint16_t>(i * 7919));
    plant.height = 0.1f + i * 0.005f;
    plant.color = glm::vec3(i / 300.0f, 0.5f, 1.0f - i / 300.0f);
    plant.normal = glm::normalize(glm::vec3(std::sin(i * 1.0f) * 0.7f, 1.0f, std::cos(i * 1.0f) * 0.7f));
    plant.spread = 0.2f;
    plants.push_back(plant);
  }
  const uint64_t before = data.edit;
  data.add(plants);
  CHECK(data.edit != before);
  CHECK_EQ(data.count(), size_t(300));
  CHECK(data.cells().size() > 10);
  size_t same = 0;
  for (const Plant &found : all(data))
    for (const Plant &plant : plants)
      if (plant.seed == found.seed) {
        CHECK_NEAR(found.at, plant.at, 1e-3f);
        CHECK_NEAR(found.normal, plant.normal, 0.02f);
        CHECK_NEAR(found.color, plant.color, 0.003f);
        CHECK_NEAR(found.height, plant.height, 1e-3f);
        CHECK_NEAR(found.spread, plant.spread, 0.003f);
        ++same;
      }
  CHECK_EQ(same, size_t(300));
  for (const auto &[place, cell] : data.cells()) {
    for (size_t i = 1; i < cell->tufts.size(); ++i)
      CHECK(cell->tufts[i - 1].seed <= cell->tufts[i].seed);
    CHECK(glm::all(glm::lessThan(cell->low, cell->high)));
  }

  // A copy has the cells of the first until one of them changes
  GrassData copy = data;
  size_t removed = 0;
  copy.change(glm::vec3(-10.0f), glm::vec3(10.0f), [&](Plant &) {
    ++removed;
    return GrassData::Change::Removed;
  });
  CHECK(removed > 5 && removed < 200);
  CHECK_EQ(copy.count(), 300 - removed);
  CHECK_EQ(data.count(), size_t(300));
  CHECK(copy.edit != data.edit);
  size_t shared = 0;
  for (const auto &[place, cell] : copy.cells())
    if (const auto it = data.cells().find(place); it != data.cells().end())
      shared += it->second == cell ? 1 : 0;
  CHECK(shared > 5);

  // One that moves goes to the cell it is in now
  GrassData one;
  one.add({plantAt(glm::vec3(1.0f), 5)});
  one.change(-kAll, kAll, [](Plant &plant) {
    plant.at = glm::vec3(-100.0f, 3.0f, 9.0f);
    return GrassData::Change::Changed;
  });
  CHECK_EQ(one.cells().size(), size_t(1));
  CHECK_NEAR(all(one).at(0).at, glm::vec3(-100.0f, 3.0f, 9.0f), 1e-3f);

  // What is no number stays out; a look or a change that finds nothing leaves the edit alone
  const uint64_t edit = one.edit;
  Plant bad = plantAt(glm::vec3(0.0f));
  bad.height = kNan;
  one.add({plantAt(glm::vec3(kNan, 0, 0)), plantAt(glm::vec3(0, std::numeric_limits<float>::infinity(), 0)), bad});
  one.change(-kAll, kAll, [](Plant &) { return GrassData::Change::None; });
  one.change(glm::vec3(kNan), glm::vec3(kNan), [](Plant &) { return GrassData::Change::Removed; });
  CHECK_EQ(one.count(), size_t(1));
  CHECK_EQ(one.edit, edit);

  std::vector<Plant> crowd(GrassData::kMostInCell + 500, plantAt(glm::vec3(4.0f)));
  GrassData full;
  full.add(crowd);
  CHECK_EQ(full.count(), GrassData::kMostInCell);
  const uint64_t filled = full.edit;
  full.add({plantAt(glm::vec3(4.0f), 0), plantAt(glm::vec3(5.0f), 1)}); // what is there is not pushed out
  CHECK_EQ(full.edit, filled);
  full.add({plantAt(glm::vec3(4.0f), 0), plantAt(glm::vec3(12.0f, 4.0f, 4.0f), 1)}); // the next cell has room
  CHECK_EQ(full.count(), GrassData::kMostInCell + 1);
  grassBrush::Settings settings;
  settings.radius = 1.0f;
  CHECK(!grassBrush::grow(
      full, glm::vec3(3.0f, 4.0f, 3.0f), settings,
      [](const glm::vec2 &at) { return grassBrush::Surface{glm::vec3(at.x, 4.0f, at.y), glm::vec3(0, 1, 0)}; }, 5));
}

TEST_CASE(grass_file_keeps_everything_and_refuses_bad_ones) {
  const std::string file = tempFile("a/b/field.grass"), bad = tempFile("bad.grass");
  GrassData data;
  grassBrush::Settings settings;
  settings.radius = 12.0f;
  grassBrush::grow(data, glm::vec3(3.0f, 0.0f, -5.0f), settings, flat, 100000);
  CHECK(data.count() > 5000);
  CHECK(data.write(file));
  const auto read = GrassData::read(file);
  CHECK(read && read->count() == data.count() && read->cells().size() == data.cells().size());
  if (read) {
    CHECK(read->write(bad)); // the same to the last byte
    std::ifstream first(file, std::ios::binary), second(bad, std::ios::binary);
    const std::string a((std::istreambuf_iterator<char>(first)), {}), b((std::istreambuf_iterator<char>(second)), {});
    CHECK(a == b);
    const auto refuses = [&](std::string bytes, const char *why) {
      std::ofstream(bad, std::ios::binary) << bytes;
      if (GrassData::read(bad))
        testing::fail(__FILE__, __LINE__, std::string("read a file that ") + why);
    };
    refuses("", "is empty");
    refuses("nothing of the kind", "is something else");
    refuses(a.substr(0, a.size() - 1), "is cut short");
    refuses(a + "x", "goes on after its end");
    std::string changed = a;
    changed[4] = 9;
    refuses(changed, "is of another version");
    changed = a;
    changed[8] = changed[9] = changed[10] = changed[11] = '\xff';
    refuses(changed, "says it has four billion cells");
    changed = a;
    changed[24] = changed[25] = changed[26] = changed[27] = '\xff';
    refuses(changed, "says a cell has four billion tufts");
    changed = a;
    changed[15] = '\x7f';
    refuses(changed, "has a cell out of the world");
  }
  CHECK(!GrassData::read(tempFile("none.grass")));
}

// Up to the density, without holes, crowding or steep ground; what is there stays until it is erased or restyled
TEST_CASE(grass_brush_grows_erases_and_restyles) {
  GrassData data;
  grassBrush::Settings settings;
  settings.radius = 3.0f;
  settings.density = 16.0f;
  CHECK(!grassBrush::grow(data, glm::vec3(0.0f), settings, flat));
  const float circle = 3.14159f * 9.0f;
  CHECK(std::abs(static_cast<float>(data.count()) - circle * 16.0f) < circle * 16.0f * 0.05f);
  const std::vector<Plant> grown = all(data);
  for (const Plant &plant : grown) {
    CHECK(glm::length(glm::vec2(plant.at.x, plant.at.z)) <= 3.001f);
    CHECK(plant.height > 0.1f && plant.height <= settings.height + 1e-3f);
  }
  float widest = 0.0f; // the largest hole: how far a place can be from the nearest tuft
  for (float x = -2.0f; x <= 2.0f; x += 0.1f)
    for (float z = -2.0f; z <= 2.0f; z += 0.1f) {
      float nearest = 9.0f;
      for (const Plant &plant : grown)
        nearest = std::min(nearest, glm::length(glm::vec2(plant.at.x - x, plant.at.z - z)));
      widest = std::max(widest, nearest);
    }
  CHECK(widest < 0.36f); // a quarter of a meter apart, on average

  const uint64_t edit = data.edit;
  CHECK(!grassBrush::grow(data, glm::vec3(0.0f), settings, flat));
  CHECK_EQ(data.edit, edit); // nothing to add, nothing to undo
  grassBrush::grow(data, glm::vec3(1.0f, 0.0f, 0.0f), settings, flat);
  const size_t both = data.count();
  CHECK(both > grown.size() * 11 / 10 && both < grown.size() * 3 / 2);

  // Nor in a wide field, wherever in its square each one is
  GrassData wide;
  grassBrush::Settings large = settings;
  large.radius = 40.0f;
  large.density = 15.0f;
  grassBrush::grow(wide, glm::vec3(300.0f, 0.0f, -700.0f), large, flat, 1000000);
  CHECK(wide.count() > 70000);
  const uint64_t planted = wide.edit;
  grassBrush::grow(wide, glm::vec3(300.0f, 0.0f, -700.0f), large, flat, 1000000);
  CHECK_EQ(wide.edit, planted);

  // On another floor right above there is room; a restyle of this one leaves that one
  const auto upstairs = [](const glm::vec2 &at) {
    return grassBrush::Surface{glm::vec3(at.x, 9.0f, at.y), glm::vec3(0.0f, 1.0f, 0.0f)};
  };
  grassBrush::grow(data, glm::vec3(0.0f, 9.0f, 0.0f), settings, upstairs);
  CHECK_EQ(data.count(), both + grown.size());
  grassBrush::Settings red = settings;
  red.color = red.otherColor = glm::vec3(1.0f, 0.0f, 0.0f);
  red.height = 1.0f;
  red.radius = 5.0f;
  grassBrush::restyle(data, glm::vec3(0.0f), red);
  CHECK_EQ(data.count(), both + grown.size());
  size_t restyled = 0;
  for (const Plant &plant : all(data)) {
    CHECK_EQ(plant.color.x > 0.9f, plant.at.y < 1.0f);
    restyled += plant.color.x > 0.9f ? 1 : 0;
  }
  CHECK_EQ(restyled, both);
  const std::vector<Plant> once = all(data);
  grassBrush::restyle(data, glm::vec3(0.0f), red);
  const std::vector<Plant> twice = all(data);
  for (size_t i = 0; i < std::min(once.size(), twice.size()); ++i) // as a drag does it
    CHECK(once[i].at == twice[i].at && once[i].height == twice[i].height && once[i].color == twice[i].color);

  grassBrush::erase(data, glm::vec3(0.0f), 10.0f - 2.5f);
  CHECK_EQ(data.count(), grown.size()); // those upstairs are beyond its reach
  grassBrush::erase(data, glm::vec3(0.0f, 9.0f, 0.0f), 4.0f);
  CHECK_EQ(data.count(), size_t(0));
  CHECK(data.cells().empty());

  // A few at a time, until there are no more; nothing where there is no ground, or a steep one
  int calls = 1;
  while (grassBrush::grow(data, glm::vec3(0.0f), settings, flat, 100) && calls < 100)
    ++calls;
  CHECK_EQ(data.count(), grown.size());
  CHECK_EQ(calls, static_cast<int>((grown.size() + 99) / 100));
  GrassData none;
  CHECK(!grassBrush::grow(none, glm::vec3(0.0f), settings, [](const glm::vec2 &) { return std::nullopt; }, 10));
  CHECK(!grassBrush::grow(none, glm::vec3(0.0f), settings, [](const glm::vec2 &at) {
    return grassBrush::Surface{glm::vec3(at.x, 0.0f, at.y), glm::normalize(glm::vec3(1.0f, 0.5f, 0.0f))};
  }));
  settings.density = kNan;
  CHECK(!grassBrush::grow(none, glm::vec3(0.0f), settings, flat));
  CHECK_EQ(none.count(), size_t(0));
}

// Sculpted, the ground takes along what stands on it, and not what is on a rock; only in the circle
TEST_CASE(grass_goes_with_the_ground) {
  const Entity ground = engine.editing().createTerrain("Ground", glm::vec3(5.0f, 2.0f, 0.0f), 64.0f, 40.0f, 65);
  const Entity entity = field(engine, 6.0f, 9.0f, 1.0f);
  engine.get<Transform>(entity).position = glm::vec3(0.0f, 1.0f, 3.0f); // the field is at 2, as the ground
  Grass &grass = engine.get<Grass>(entity);
  grass.edit().add({plantAt(glm::vec3(0.0f, 1.8f, 0.0f), 77)}); // on a rock
  const size_t count = grass.data->count();
  const std::shared_ptr<GrassData> undo = grass.data;
  Terrain &terrain = engine.get<Terrain>(ground);
  changeGroundUnderGrass(
      engine.getComponentManager(), terrain, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(0, 2, 3), 4.0f, [&] {
        TerrainData &data = terrain.edit();
        for (int z = 0; z < data.samples; ++z)
          for (int x = 0; x < data.samples; ++x)
            data.heights[data.at(x, z)] = static_cast<uint16_t>(data.heights[data.at(x, z)] + x * 80);
        data.touch();
      });
  CHECK_EQ(grass.data->count(), count);
  CHECK(grass.data != undo);
  size_t moved = 0, rock = 0;
  for (const Plant &plant : all(*grass.data)) {
    const glm::vec3 at = plant.at + glm::vec3(0.0f, 1.0f, 3.0f);
    if (plant.seed == 77 && plant.at.y > 1.7f && plant.at.y < 1.9f &&
        glm::length(glm::vec2(plant.at.x, plant.at.z)) < 0.01f)
      ++rock;
    else if (glm::length(glm::vec2(plant.at.x, plant.at.z)) < 3.99f) {
      CHECK_NEAR(at.y, *engine.terrainHeight(at.x, at.z), 2e-3f);
      CHECK(plant.normal.x < -0.02f);
      ++moved;
    } else if (glm::length(glm::vec2(plant.at.x, plant.at.z)) > 4.01f)
      CHECK_NEAR(at.y, 2.0f, 2e-3f);
  }
  CHECK_EQ(rock, size_t(1));
  CHECK(moved > 300);
  for (const Plant &plant : all(*undo))
    CHECK(plant.seed == 77 || std::abs(plant.at.y - 1.0f) < 2e-3f);

  // Two that share their tufts, as after a paste, each go along; and with a change of the whole ground
  const Entity second = field(engine, 1.0f);
  engine.get<Transform>(second).position = engine.get<Transform>(entity).position;
  engine.get<Grass>(second).data = engine.get<Grass>(entity).data;
  changeGroundUnderGrass(engine.getComponentManager(), terrain, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(5, 2, 0), 64.0f,
                         [&] { terrain.height = 80.0f; });
  for (const Entity each : {entity, second}) {
    CHECK_EQ(engine.get<Grass>(each).data->count(), count);
    for (const Plant &plant : all(*engine.get<Grass>(each).data))
      if (plant.seed != 77 && glm::length(glm::vec2(plant.at.x, plant.at.z)) < 3.99f) // those on the ground
        CHECK_NEAR(plant.at.y + 1.0f, *engine.terrainHeight(plant.at.x, plant.at.z + 3.0f), 3e-3f);
  }
}

// What stood where a hole is dug goes with the ground; what is beside it, or on a rock over it, stays
TEST_CASE(grass_goes_away_over_a_hole) {
  const Entity ground = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 64.0f, 40.0f, 65);
  const Entity entity = field(engine, 10.0f, 9.0f);
  Grass &grass = engine.get<Grass>(entity);
  grass.edit().add({plantAt(glm::vec3(0.0f, 1.8f, 0.0f), 77)});
  const std::shared_ptr<GrassData> undo = grass.data;
  const size_t count = undo->count();
  Terrain &terrain = engine.get<Terrain>(ground);
  changeGroundUnderGrass(engine.getComponentManager(), terrain, glm::vec3(0.0f), glm::vec3(0.0f), 6.0f, [&] {
    terrainBrush::Dab dab;
    dab.tool = terrainBrush::Tool::Dig;
    dab.center = glm::vec2(32.0f);
    dab.radius = 4.0f;
    dab.amount = 1.0f;
    CHECK(terrainBrush::apply(terrain.edit(), dab));
  });
  CHECK_EQ(undo->count(), count);
  CHECK(grass.data->count() < count - 300);
  size_t rock = 0;
  for (const Plant &plant : all(*grass.data)) {
    if (plant.at.y > 1.0f)
      ++rock;
    else
      CHECK(engine.terrainHeight(plant.at.x, plant.at.z).has_value());
  }
  CHECK_EQ(rock, size_t(1));
}

// A file that cannot be read is not lost: a save leaves it alone, and when something was made in its place it is kept
// under another name. The same for a terrain's.
TEST_CASE(grass_and_terrain_files_that_cannot_be_read_are_kept) {
  const std::string scene = tempFile("broken.json"), file = tempFile("broken.grass"),
                    heights = tempFile("broken.terrain");
  const auto bytesOf = [](const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
  };
  engine.get<Grass>(field(engine, 4.0f)).path = file;
  const Entity ground = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 64.0f, 40.0f, 65);
  engine.get<Terrain>(ground).path = heights;
  Grass &again = engine.get<Grass>(field(engine, 1.0f)); // two of the same file
  again.path = file;
  again.data = engine.get<Grass>(engine.find("Meadow").id()).data;
  CHECK(testing::saveWholeScene(engine, scene));
  auto broken = std::make_shared<std::pair<std::string, std::string>>(bytesOf(file), bytesOf(heights));
  broken->first.pop_back();
  broken->second.pop_back();
  std::ofstream(file, std::ios::binary) << broken->first;
  std::ofstream(heights, std::ios::binary) << broken->second;
  steps.step(1, [&engine, scene] { engine.loadScene(scene); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 600,
              [&engine, scene, file, heights, bytesOf, broken] {
                Grass &grass = engine.get<Grass>(engine.find("Meadow").id());
                CHECK_EQ(grass.data->count(), size_t(0));
                CHECK(testing::saveWholeScene(engine, scene));
                CHECK(bytesOf(file) == broken->first);
                CHECK(bytesOf(heights) == broken->second);
                CHECK(!std::filesystem::exists(file + ".bad"));
                engine.getComponentManager().forEachComponent<Grass>([&](Entity each, Grass &other) {
                  if (&other != &grass)
                    engine.entity(each).destroy();
                });

                grass.edit().add({plantAt(glm::vec3(1.0f))});
                engine.get<Terrain>(engine.find("Ground").id()).edit().touch();
                CHECK(testing::saveWholeScene(engine, scene));
                CHECK(bytesOf(file + ".bad") == broken->first);
                CHECK(bytesOf(heights + ".bad") == broken->second);
                const auto read = GrassData::read(file);
                CHECK(read && read->count() == 1);
                CHECK(TerrainData::read(heights).has_value());
                const std::string saved = bytesOf(file);
                grass.edit().add({plantAt(glm::vec3(2.0f))}); // from now on as any other
                CHECK(testing::saveWholeScene(engine, scene));
                CHECK(bytesOf(file) != saved);
                CHECK(!std::filesystem::exists(file + ".bad2"));
              });
}

// A scene keeps it, with its file; a saved scene does not write what has not changed; a copy has a file of its own; an
// undo brings back what no file has; and what a file has wrong is put right
TEST_CASE(grass_scene_copies_and_undo) {
  const std::string scene = tempFile("scene.json"), file = tempFile("scene.grass");
  const Entity entity = field(engine, 4.0f);
  Grass &grass = engine.get<Grass>(entity);
  grass.path = file;
  grass.range = 33.0f;
  grass.wind = 0.7f;
  grass.windDirection = 120.0f;
  grass.bladeWidth = 0.02f;
  grass.bends = false;
  const size_t count = grass.data->count();
  CHECK(testing::saveWholeScene(engine, scene));
  CHECK(std::filesystem::exists(file));
  const auto time = std::filesystem::last_write_time(file) - std::chrono::hours(1);
  std::filesystem::last_write_time(file, time);
  CHECK(testing::saveWholeScene(engine, scene));
  CHECK(std::filesystem::last_write_time(file) == time);

  auto &serializer = engine.getSceneSerializer();
  std::string text = serializer.copyToJson(entity);
  for (Entity copy : serializer.pasteFromJson(text)) {
    Grass &pasted = engine.get<Grass>(copy);
    CHECK(pasted.path != file && !pasted.path.empty());
    CHECK_EQ(pasted.data->count(), count);
    grassBrush::erase(pasted.edit(), glm::vec3(0.0f), 50.0f);
    CHECK_EQ(engine.get<Grass>(entity).data->count(), count);
    engine.entity(copy).destroy();
  }

  // A stroke that no file has, undone and redone, and brought back after the entity went
  engine.editing().beginCheckpoint();
  grassBrush::erase(engine.get<Grass>(entity).edit(), glm::vec3(0.0f), 2.0f);
  engine.editing().endCheckpoint();
  const size_t less = engine.get<Grass>(entity).data->count();
  CHECK(less < count);
  steps.step(2, [&engine] { engine.editing().undo(); });
  steps.step(4, [&engine, count] {
    CHECK_EQ(engine.get<Grass>(engine.find("Meadow").id()).data->count(), count);
    engine.editing().redo();
  });
  steps.step(4, [&engine, less] {
    CHECK_EQ(engine.get<Grass>(engine.find("Meadow").id()).data->count(), less);
    engine.editing().beginCheckpoint();
    engine.find("Meadow").destroy();
    engine.editing().endCheckpoint();
  });
  steps.step(2, [&engine] { engine.editing().undo(); });
  steps.step(4, [&engine, less, scene, text] {
    const GameEntity back = engine.find("Meadow");
    CHECK(back.valid() && back.has("Grass"));
    CHECK_EQ(engine.get<Grass>(back.id()).data->count(), less);
    std::string odd = text;
    const auto set = [&](const std::string &key, const std::string &value) {
      const size_t at = odd.find("\"" + key + "\":");
      CHECK(at != std::string::npos);
      if (at != std::string::npos)
        odd.replace(at, odd.find_first_of(",}\n", at) - at, "\"" + key + "\": " + value);
    };
    set("range", "1e39");
    set("wind", "-4");
    set("bladeWidth", "900");
    for (Entity each : engine.getSceneSerializer().pasteFromJson(odd)) {
      const Grass &put = engine.get<Grass>(each);
      CHECK_EQ(put.range, 60.0f);
      CHECK_EQ(put.wind, 0.0f);
      CHECK_EQ(put.bladeWidth, 0.5f);
      engine.entity(each).destroy();
    }
    engine.loadScene(scene);
  });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 600,
              [&engine, count, scene, file] {
                const GameEntity again = engine.find("Meadow");
                CHECK(again.valid() && again.grass());
                if (again.grass()) {
                  CHECK_EQ(again.grass()->data->count(), count);
                  CHECK_EQ(again.grass()->range, 33.0f);
                  CHECK_EQ(again.grass()->wind, 0.7f);
                  CHECK_EQ(again.grass()->windDirection, 120.0f);
                  CHECK_EQ(again.grass()->bladeWidth, 0.02f);
                  CHECK(!again.grass()->bends);
                }
                std::filesystem::remove(scene);
                std::filesystem::remove(file);
              });
}

// Drawn in its color on the ground; not where it is not seen, not beyond its range, not when the player has none of it;
// and the GPU lets go of what is not used
TEST_CASE(grass_is_drawn_where_it_is_seen) {
  light(engine);
  const Entity entity = field(engine, 20.0f);
  engine.get<Grass>(entity).wind = 0.0f;
  const std::string path = tempFile("drawn.bmp");
  auto whole = std::make_shared<GrassRenderer::Stats>();
  look(engine, glm::vec3(0.0f, 1.7f, 22.0f), glm::vec3(0.0f, 0.0f, 10.0f));
  steps.step(4, [&engine, path, whole] {
    *whole = renderOf(engine).grassStats();
    CHECK(whole->cells >= 6 && whole->tufts > 3000);
    CHECK(whole->uploaded >= whole->cells);
    CHECK_EQ(whole->occluded, 0);
    CHECK_EQ(whole->bent, 0);
    engine.captureScreenshot(path, 0.0f, false);
  });
  steps.step(3, [&engine, path, whole] {
    glm::vec3 sum(0.0f);
    for (int i = 0; i < 100; ++i)
      sum += readPicture(path).at(0.3f + 0.004f * i, 0.62f) / 100.0f;
    CHECK(sum.y > sum.x * 1.1f && sum.y > sum.z * 1.5f && sum.y > 25.0f);
    engine.graphics().setGrassDensity(0.5f);
  });
  steps.step(3, [&engine, whole] {
    const int half = renderOf(engine).grassStats().tufts;
    CHECK(half > whole->tufts * 4 / 10 && half < whole->tufts * 7 / 10);
    engine.graphics().setGrassDensity(0.0f);
  });
  steps.step(3, [&engine] {
    CHECK_EQ(renderOf(engine).grassStats().tufts, 0);
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    engine.graphics().setGrassDensity(kNan);
    CHECK_EQ(engine.graphics().grassDensity(), 0.0f);
    engine.graphics().setGrassDensity(7.0f);
    CHECK_EQ(engine.graphics().grassDensity(), 1.0f);
    look(engine, glm::vec3(0.0f, 1.7f, 22.0f), glm::vec3(0.0f, 1.7f, 40.0f)); // the back to it
  });
  steps.step(3, [&engine] {
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    CHECK(renderOf(engine).grassStats().uploaded > 0); // there, for when the camera turns
    look(engine, glm::vec3(0.0f, 1.7f, 90.0f), glm::vec3(0.0f, 0.0f, 10.0f));
  });
  steps.step(3, [&engine, entity] {
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    engine.get<Grass>(entity).range = 120.0f;
  });
  steps.step(3, [&engine, entity] {
    CHECK(renderOf(engine).grassStats().cells > 0);
    engine.getComponentManager().addInPlace<Hidden>(entity);
  });
  steps.step(3, [&engine, entity] {
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    engine.getComponentManager().removeComponent<Hidden>(entity);
    Grass &grass = engine.get<Grass>(entity); // what a script may do
    grass.wind = grass.windDirection = grass.bladeWidth = kNan;
  });
  steps.step(2, [&engine, entity] { engine.get<Grass>(entity).range = kNan; });
  // One that is nowhere is not drawn, and the one next to it is
  steps.step(2, [&engine, entity] {
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    engine.get<Grass>(entity).range = 120.0f;
    engine.get<Transform>(field(engine, 20.0f)).position.x = kNan;
  });
  steps.step(3, [&engine, entity] {
    CHECK(renderOf(engine).grassStats().cells > 0);
    engine.get<Transform>(entity).position.z = std::numeric_limits<float>::infinity();
  });
  steps.step(3, [&engine] {
    CHECK_EQ(renderOf(engine).grassStats().cells, 0);
    std::vector<Entity> both;
    engine.getComponentManager().forEachComponent<Grass>([&](Entity each, Grass &) { both.push_back(each); });
    CHECK_EQ(both.size(), size_t(2));
    for (Entity each : both)
      engine.entity(each).destroy();
  });
  steps.step(50, [&engine] { CHECK_EQ(renderOf(engine).grassStats().uploaded, 0); });
}

// Tall grass in a storm shows as far as the wind takes it, though where it stands is out of the view
TEST_CASE(grass_in_a_storm_reaches_into_the_view) {
  light(engine);
  const Entity entity = engine.entities().create("Meadow").withTransform(glm::vec3(0.0f)).build();
  Grass &grass = engine.getComponentManager().addInPlace<Grass>(entity);
  std::vector<Plant> plants;
  for (int i = 0; i < 400; ++i) {
    Plant plant = plantAt(glm::vec3(0.1f, 0.0f, 0.0002f * i), static_cast<uint16_t>(i * 163));
    plant.height = 2.0f;
    plant.spread = 0.05f;
    plants.push_back(plant);
  }
  grass.edit().add(plants);
  grass.wind = 2.0f;
  grass.windDirection = 90.0f; // to +x
  grass.bladeWidth = 0.05f;
  const std::string with = tempFile("storm.bmp"), without = tempFile("calm.bmp");
  // Through a long lens, the view's left side is 2.62 from where the grass stands
  const float half = 10.0f * std::tan(glm::radians(5.0f)) * 16.0f / 9.0f;
  look(engine, glm::vec3(2.72f + half, 1.3f, 10.0f), glm::vec3(2.72f + half, 1.3f, 0.0f));
  engine.get<Camera>(engine.find("TestCamera").id()).fov = 10.0f;
  engine.time().setPaused(true);
  steps.step(4, [&engine, with] {
    CHECK(renderOf(engine).grassStats().cells > 0);
    engine.captureScreenshot(with, 0.0f, false);
  });
  steps.step(3, [&engine] { engine.graphics().setGrassDensity(0.0f); });
  steps.step(3, [&engine, without] { engine.captureScreenshot(without, 0.0f, false); });
  steps.step(3, [&engine, with, without] {
    const int blades = between(readPicture(with), readPicture(without)).many;
    printf("[grass] %d pixels of a storm\n", blades);
    CHECK(blades > 20);
    engine.graphics().setGrassDensity(1.0f);
    engine.time().setPaused(false);
  });
}

// Behind a wall it is not drawn, and the picture is the same as when it is
TEST_CASE(grass_behind_a_wall_is_left_out) {
  light(engine);
  engine.get<Grass>(field(engine, 24.0f)).wind = 0.0f;
  engine.create("Wall", Desc("box").at(0, 3, 12).size(40, 8, 0.5f));
  look(engine, glm::vec3(0.0f, 1.7f, 20.0f), glm::vec3(0.0f, 1.2f, 0.0f));
  const std::string on = tempFile("wall_on.bmp"), off = tempFile("wall_off.bmp");
  auto drawn = std::make_shared<int>(0);
  steps.step(5, [&engine, on, drawn] {
    const GrassRenderer::Stats &stats = renderOf(engine).grassStats();
    CHECK(stats.occluded >= 8);
    CHECK(stats.cells > 0); // on this side of it
    *drawn = stats.tufts;
    engine.captureScreenshot(on, 0.0f, false);
  });
  steps.step(3, [&engine] { engine.graphics().setOcclusionCulling(false); });
  steps.step(3, [&engine, off, drawn] {
    CHECK_EQ(renderOf(engine).grassStats().occluded, 0);
    CHECK(renderOf(engine).grassStats().tufts > *drawn * 3 / 2);
    engine.captureScreenshot(off, 0.0f, false);
  });
  steps.step(3, [&engine, on, off] {
    const Picture a = readPicture(on), b = readPicture(off);
    CHECK_EQ(between(a, b).many, 0);
    CHECK(between(a, b).mean < 0.01f);
    engine.graphics().setOcclusionCulling(true);
    look(engine, glm::vec3(0.0f, 1.7f, 10.0f), glm::vec3(0.0f, 1.2f, 0.0f)); // past the wall
  });
  steps.step(1, [&engine] { CHECK_EQ(renderOf(engine).grassStats().occluded, 0); });
}

// A step of a tenth of a millimeter over a distance where the blades lose a step, or their cell some tufts, does not
// show; nor does anything stand out at the end of the range
TEST_CASE(grass_does_not_pop_with_the_distance) {
  light(engine);
  const Entity entity = field(engine, 28.0f);
  Grass &grass = engine.get<Grass>(entity);
  grass.wind = 0.0f;
  grass.range = 30.0f;
  struct Pair {
    float distance;
    std::string before, after;
  };
  auto pairs = std::make_shared<std::vector<Pair>>();
  // The cell in front of the camera, which is as high as somebody's eyes
  const GrassCell &cell = *grass.data->cells().at(glm::ivec3(0, 0, -1));
  const float x = (cell.low.x + cell.high.x) * 0.5f, up = 1.7f - cell.high.y;
  for (float distance : {GrassRenderer::kFourStepsTo, GrassRenderer::kTwoStepsTo, 4.5f, 14.0f, 29.99f}) {
    const std::string name = tempFile("pop" + std::to_string(static_cast<int>(distance)));
    pairs->push_back({distance, name + "a.bmp", name + "b.bmp"});
    for (const bool after : {false, true}) {
      const float away = distance + (after ? 5e-5f : -5e-5f), at = cell.high.z + std::sqrt(away * away - up * up);
      const size_t which = pairs->size() - 1;
      steps.step(1, [&engine, x, at] { look(engine, glm::vec3(x, 1.7f, at), glm::vec3(x, 0.9f, at - 5.0f)); });
      steps.step(2, [&engine, pairs, which, after] {
        engine.captureScreenshot(after ? pairs->at(which).after : pairs->at(which).before, 0.0f, false);
      });
      steps.step(2, [] {});
    }
  }
  steps.step(0, [pairs] {
    std::vector<Difference> found;
    for (const Pair &pair : *pairs) {
      found.push_back(between(readPicture(pair.before), readPicture(pair.after)));
      printf("[grass] at %.2f m: mean %.4f, %d pixels over 24\n", pair.distance, found.back().mean, found.back().many);
    }
    // At 4.5 and 14 m nothing changes but the place: as much as that is what a step does
    const float usual = std::max(found[2].mean, found[3].mean);
    const int usually = std::max(found[2].many, found[3].many);
    for (const size_t which : {0, 1, 4}) {
      CHECK(found[which].mean < usual * 1.7f + 0.005f);
      CHECK(found[which].many < usually * 17 / 10 + 20);
    }
  });
}

// It leans away from who walks there, a character or an agent, where they are; not from who is on the floor above
TEST_CASE(grass_bends_under_characters) {
  light(engine);
  const Entity entity = field(engine, 8.0f);
  engine.get<Grass>(entity).wind = 0.0f;
  look(engine, glm::vec3(0.0f, 5.0f, 5.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  const std::string rest = tempFile("rest.bmp"), bent = tempFile("bent.bmp"), other = tempFile("other.bmp");
  steps.step(4, [&engine, rest] { engine.captureScreenshot(rest, 0.0f, false); });
  steps.step(3, [&engine] {
    CHECK_EQ(renderOf(engine).grassStats().bent, 0);
    engine.time().setPaused(true); // it stays there, on no floor
    const Entity walker = engine.entities().create("Walker").withTransform(glm::vec3(0.0f, 0.9f, 0.0f)).build();
    engine.getComponentManager().addInPlace<CharacterController>(walker);
  });
  steps.step(3, [&engine, bent] {
    CHECK(renderOf(engine).grassStats().bent >= 1);
    engine.captureScreenshot(bent, 0.0f, false);
  });
  steps.step(3, [&engine, rest, bent] {
    const Picture a = readPicture(rest), b = readPicture(bent);
    const Difference all = between(a, b);
    CHECK(all.many > 300); // around the feet
    int far = 0;
    for (int py = 0; py < a.height; ++py)
      for (int px = 0; px < a.width; ++px) {
        const glm::vec3 d = glm::abs(a.pixels[static_cast<size_t>(py) * a.width + px] -
                                     b.pixels[static_cast<size_t>(py) * b.width + px]);
        if (std::max({d.x, d.y, d.z}) > 24.0f && std::abs(px - a.width / 2) > a.width / 5)
          ++far;
      }
    CHECK_EQ(far, 0);
    engine.get<Transform>(engine.find("Walker").id()).position.y = 4.9f; // on the floor above
  });
  steps.step(3, [&engine, other] { engine.captureScreenshot(other, 0.0f, false); });
  steps.step(3, [&engine, rest, other] {
    CHECK_EQ(between(readPicture(rest), readPicture(other)).many, 0);
    engine.find("Walker").destroy();
    const Entity agent = engine.entities().create("Agent").withTransform(glm::vec3(0.0f)).build();
    engine.getComponentManager().addInPlace<NavAgent>(agent); // its place is its feet
  });
  steps.step(3, [&engine, other] {
    CHECK(renderOf(engine).grassStats().bent >= 1);
    engine.captureScreenshot(other, 0.0f, false);
  });
  steps.step(3, [&engine, entity, bent, other] {
    CHECK_EQ(between(readPicture(bent), readPicture(other)).many, 0); // the same feet, as wide
    engine.get<Grass>(entity).bends = false;
  });
  steps.step(3, [&engine] {
    CHECK_EQ(renderOf(engine).grassStats().bent, 0);
    engine.time().setPaused(false);
  });
}
