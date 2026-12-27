// Terrain: its data, its file, the ray to it, the brush, what scenes and undo keep, the ground's physics and
// navigation, its holes (the same for the eye, the feet, the paths and the light), how it looks (hills are there,
// painted, lit, and throw shadows), and how the detail goes with the distance.

#include "components/camera.h"
#include "components/grass.h"
#include "components/hidden.h"
#include "components/light.h"
#include "components/lightProbeVolume.h"
#include "components/model.h"
#include "components/rigidBody.h"
#include "components/skybox.h"
#include "components/terrain.h"
#include "components/transform.h"
#include "describe.h"
#include "editor/terrainBrush.h"
#include "engine/engine.h"
#include "picture.h"
#include "rendering/lightProbes.h"
#include "systems/physics/physicsSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/scene/navigationSystem.h"
#include "systems/scene/sceneSerializer.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace {
std::string tempFile(const std::string &name) {
  static const std::string folder = testing::tempDir("terrain");
  return folder + "/" + name;
}

// A round hill in the middle, a quarter of the ground wide, `top` world units tall
void addHill(Terrain &terrain, float top) {
  TerrainData &data = terrain.edit();
  for (int z = 0; z < data.samples; ++z)
    for (int x = 0; x < data.samples; ++x) {
      const float d = glm::length(glm::vec2(x, z) / static_cast<float>(data.samples - 1) - 0.5f) * 8.0f;
      data.heights[data.at(x, z)] = static_cast<uint16_t>(
          TerrainData::kFlat + (d < 1.0f ? (1.0f - d * d) * (1.0f - d * d) * top / terrain.height * 65535.0f : 0.0f));
    }
  data.touch();
}

Terrain &ground(Engine &engine, Entity entity) { return engine.get<Terrain>(entity); }

void look(Engine &engine, const glm::vec3 &from, const glm::vec3 &target) {
  Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
  camera.lookAt(from, target);
  camera.fov = 60.0f;
  camera.viewDistance = 1000.0f;
  camera.shadowDistance = 200.0f;
}

glm::vec3 pixelAt(const std::string &path, float x, float y) {
  SDL_Surface *loaded = SDL_LoadBMP(path.c_str());
  SDL_Surface *rgba = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : nullptr;
  SDL_DestroySurface(loaded);
  if (!rgba) {
    testing::context().fail("cannot read the screenshot " + path);
    return glm::vec3(0.0f);
  }
  // Of a few pixels around, since the paint is uneven
  glm::vec3 sum(0.0f);
  int count = 0;
  for (int dy = -4; dy <= 4; ++dy)
    for (int dx = -4; dx <= 4; ++dx) {
      const int px = static_cast<int>(x * rgba->w) + dx, py = static_cast<int>(y * rgba->h) + dy;
      if (px < 0 || py < 0 || px >= rgba->w || py >= rgba->h)
        continue;
      const uint8_t *p = static_cast<const uint8_t *>(rgba->pixels) + py * rgba->pitch + px * 4;
      sum += glm::vec3(p[0], p[1], p[2]);
      ++count;
    }
  SDL_DestroySurface(rgba);
  return sum / static_cast<float>(count);
}

// A hole around a place, in samples
void digAt(TerrainData &data, const glm::vec2 &center, float radius, bool fill = false) {
  terrainBrush::Dab dab;
  dab.tool = fill ? terrainBrush::Tool::Fill : terrainBrush::Tool::Dig;
  dab.center = center;
  dab.radius = radius;
  dab.amount = 1.0f;
  terrainBrush::apply(data, dab);
}

const RenderStats &statsOf(Engine &engine) {
  return engine.getSystemManager().getSystem<RenderSystem>().getRenderer().getLastFrameStats();
}
} // namespace

TEST_CASE(terrain_data_samples_resample_and_import) {
  CHECK_EQ(TerrainData::validSamples(0), 33);
  CHECK_EQ(TerrainData::validSamples(257), 257);
  CHECK_EQ(TerrainData::validSamples(250), 257);
  CHECK_EQ(TerrainData::validSamples(100000), 2049);

  Terrain terrain;
  addHill(terrain, 20.0f);
  const float before = *terrain::heightAt(terrain, glm::vec3(0.0f), 0.0f, 0.0f);
  CHECK_NEAR(before, 20.0f, 0.01f);
  const uint64_t edit = terrain.data->edit;
  terrain.edit().resample(129);
  CHECK_EQ(terrain.data->samples, 129);
  CHECK(terrain.data->edit != edit);
  CHECK_NEAR(*terrain::heightAt(terrain, glm::vec3(0.0f), 0.0f, 0.0f), 20.0f, 0.1f);
  CHECK_NEAR(*terrain::heightAt(terrain, glm::vec3(0.0f), 10.0f, 5.0f), 15.0f, 2.0f);
  for (const glm::u8vec4 &weight : terrain.data->weights)
    if (weight.x + weight.y + weight.z + weight.w != 255)
      testing::context().fail("the layers do not add up");

  // A raw heightmap: a slope from the lowest to the highest along x
  const std::string file = tempFile("terrain_test.r16");
  {
    std::ofstream out(file, std::ios::binary);
    for (int z = 0; z < 64; ++z)
      for (int x = 0; x < 64; ++x) {
        const uint16_t value = static_cast<uint16_t>(x * 65535 / 63);
        out.write(reinterpret_cast<const char *>(&value), 2);
      }
  }
  CHECK(terrain.edit().importHeightmap(file));
  CHECK_NEAR(*terrain::heightAt(terrain, glm::vec3(0.0f), -127.9f, 3.0f), -40.0f, 0.1f);
  CHECK_NEAR(*terrain::heightAt(terrain, glm::vec3(0.0f), 127.9f, 3.0f), 40.0f, 0.1f);
  CHECK(!terrain.edit().importHeightmap(tempFile("terrain_missing.png")));
  {
    std::ofstream out(file, std::ios::binary);
    out << "not square";
    out << "!";
  }
  CHECK(!terrain.edit().importHeightmap(file));
  std::filesystem::remove(file);
}

TEST_CASE(terrain_file_keeps_everything_and_refuses_bad_ones) {
  const std::string file = tempFile("terrain_test.terrain");
  TerrainData data(65);
  data.heights[data.at(3, 5)] = 12345;
  data.weights[data.at(3, 5)] = glm::u8vec4(1, 2, 3, 249);
  CHECK(data.write(file));
  const auto read = TerrainData::read(file);
  CHECK(read.has_value());
  if (read) {
    CHECK_EQ(read->samples, 65);
    CHECK(read->heights == data.heights);
    CHECK(read->weights == data.weights);
    CHECK_EQ(read->contentHash(), data.contentHash());
  }
  std::filesystem::resize_file(file, 1000);
  CHECK(!TerrainData::read(file));
  {
    std::ofstream out(file, std::ios::binary);
    out << "something else entirely";
  }
  CHECK(!TerrainData::read(file));
  std::filesystem::remove(file);
  CHECK(!TerrainData::read(file));
}

TEST_CASE(terrain_ray_finds_the_ground_from_above) {
  Terrain terrain;
  const glm::vec3 origin(100.0f, 5.0f, -50.0f);
  terrain.edit();
  const auto flat =
      terrain::raycast(terrain, origin, origin + glm::vec3(3.0f, 30.0f, 3.0f), glm::vec3(0, -2, 0), 1000.0f);
  CHECK(flat.has_value());
  if (flat) {
    CHECK_NEAR(flat->point.y, 5.0f, 0.01f);
    CHECK_NEAR(flat->distance, 30.0f, 0.01f);
    CHECK_NEAR(flat->normal.y, 1.0f, 0.001f);
  }
  addHill(terrain, 20.0f);
  // Level, into the side of the hill
  const auto side =
      terrain::raycast(terrain, origin, origin + glm::vec3(-100.0f, 10.0f, 0.0f), glm::vec3(1, 0, 0), 1000.0f);
  CHECK(side.has_value());
  if (side) {
    CHECK_NEAR(side->point.y, 15.0f, 0.01f);
    CHECK(side->point.x < origin.x);
    CHECK(side->normal.x < -0.2f);
    CHECK_NEAR(*terrain::heightAt(terrain, origin, side->point.x, side->point.z), 15.0f, 0.05f);
  }
  CHECK(!terrain::raycast(terrain, origin, origin + glm::vec3(-100.0f, 30.0f, 0.0f), glm::vec3(1, 0, 0), 1000.0f));
  CHECK(!terrain::raycast(terrain, origin, origin + glm::vec3(3.0f, 30.0f, 3.0f), glm::vec3(0, -1, 0), 5.0f));
  CHECK(!terrain::raycast(terrain, origin, origin + glm::vec3(500.0f, 30.0f, 0.0f), glm::vec3(0, -1, 0), 1000.0f));
  CHECK(
      !terrain::raycast(terrain, origin, origin + glm::vec3(0.0f, -30.0f, 0.0f), glm::vec3(0, 1, 0), 1000.0f)); // below
  CHECK(!terrain::heightAt(terrain, origin, origin.x + 129.0f, origin.z));
  CHECK_EQ(terrain::layerAt(terrain, origin, origin.x + 129.0f, origin.z), -1);
}

TEST_CASE(terrain_brush_raises_smooths_flattens_and_paints) {
  using terrainBrush::Tool;
  TerrainData data(65);
  const size_t middle = data.at(32, 32), beyond = data.at(50, 32);
  terrainBrush::Dab dab;
  dab.center = glm::vec2(32.0f);
  dab.radius = 10.0f;
  dab.amount = 1000.0f;
  CHECK(!terrainBrush::apply(data, dab)); // no tool
  dab.tool = Tool::Raise;
  const uint64_t edit = data.edit;
  CHECK(terrainBrush::apply(data, dab));
  CHECK_EQ(data.heights[middle], TerrainData::kFlat + 1000);
  CHECK(data.heights[data.at(37, 32)] > TerrainData::kFlat &&
        data.heights[data.at(37, 32)] < TerrainData::kFlat + 1000);
  CHECK_EQ(data.heights[beyond], TerrainData::kFlat);
  CHECK_EQ(data.previousEdit, edit);
  CHECK(data.changed == glm::ivec4(22, 22, 42, 42));
  dab.tool = Tool::Smooth;
  dab.amount = 1.0f;
  CHECK(terrainBrush::apply(data, dab));
  CHECK(data.heights[middle] < TerrainData::kFlat + 1000);
  dab.tool = Tool::Flatten;
  dab.target = 40000.0f;
  CHECK(terrainBrush::apply(data, dab));
  CHECK_EQ(data.heights[middle], 40000);
  dab.tool = Tool::Lower;
  dab.amount = 1e9f; // to the bottom, and not around to the top
  CHECK(terrainBrush::apply(data, dab));
  CHECK_EQ(data.heights[middle], 0);

  dab.tool = Tool::Paint;
  dab.amount = 0.3f;
  for (int layer : {2, 1, 2, 3}) {
    dab.layer = layer;
    for (int i = 0; i < 5; ++i)
      CHECK(terrainBrush::apply(data, dab));
  }
  for (const glm::u8vec4 &weight : data.weights)
    if (weight.x + weight.y + weight.z + weight.w != 255)
      testing::context().fail("the layers do not add up");
  CHECK(data.weights[middle].w > 150 && data.weights[middle].z > 20);
  for (int i = 0; i < 400; ++i)
    terrainBrush::apply(data, dab);
  CHECK_EQ(static_cast<int>(data.weights[middle].w), 255);
  CHECK_EQ(static_cast<int>(data.weights[beyond].x), 255);

  dab.center = glm::vec2(-50.0f, 32.0f); // off the ground
  CHECK(!terrainBrush::apply(data, dab));
  dab.center = glm::vec2(0.0f); // half off
  CHECK(terrainBrush::apply(data, dab));
  dab.center = glm::vec2(std::nanf(""), 3.0f);
  CHECK(!terrainBrush::apply(data, dab));
}

// A scene keeps it, with its file; a saved scene does not write what has not changed; a copy has a file of its own
TEST_CASE(terrain_scene_and_copies) {
  const std::string scene = tempFile("terrain_scene.json"), file = tempFile("terrain_scene.terrain");
  std::filesystem::remove(file);
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 100.0f, 50.0f, 65);
  ground(engine, entity).path = file;
  ground(engine, entity).layers[2].color = glm::vec3(0.1f, 0.2f, 0.3f);
  addHill(ground(engine, entity), 20.0f);
  CHECK(testing::saveWholeScene(engine, scene));
  CHECK(std::filesystem::exists(file));
  const auto time = std::filesystem::last_write_time(file) - std::chrono::hours(1);
  std::filesystem::last_write_time(file, time);
  CHECK(testing::saveWholeScene(engine, scene));
  CHECK(std::filesystem::last_write_time(file) == time);

  auto &serializer = engine.getSceneSerializer();
  const std::string text = serializer.copyToJson(entity);
  const auto created = serializer.pasteFromJson(text);
  CHECK_EQ(created.size(), size_t(1));
  if (!created.empty()) {
    Terrain &copy = ground(engine, created[0]);
    CHECK(copy.path != file && !copy.path.empty());
    CHECK_NEAR(*terrain::heightAt(copy, glm::vec3(0.0f), 0.0f, 0.0f), 20.0f, 0.01f);
    copy.edit().heights.assign(copy.data->heights.size(), 0); // which is not the other's
    CHECK_NEAR(*engine.terrainHeight(0.0f, 0.0f), 20.0f, 0.01f);
    engine.entity(created[0]).destroy();
  }
  engine.loadScene(scene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 600,
              [&engine, scene, file] {
                const GameEntity again = engine.find("Ground");
                CHECK(again.valid());
                if (again.valid()) {
                  Terrain &terrain = ground(engine, again.id());
                  CHECK_EQ(terrain.size, 100.0f);
                  CHECK_EQ(terrain.height, 50.0f);
                  CHECK_NEAR(terrain.layers[2].color.y, 0.2f, 1e-5f);
                  CHECK_NEAR(*engine.terrainHeight(0.0f, 0.0f), 20.0f, 0.01f);
                  CHECK(!engine.terrainHeight(51.0f, 0.0f));
                  CHECK_EQ(engine.terrainLayer(0.0f, 0.0f), 1);
                  CHECK_EQ(engine.terrainLayer(51.0f, 0.0f), 0);
                }
                std::filesystem::remove(scene);
                std::filesystem::remove(file);
              });
}

// A stroke of the brush is undone, redone, and saved after it was undone
TEST_CASE(terrain_undo) {
  const std::string scene = tempFile("terrain_undo.json"), file = tempFile("terrain_undo.terrain");
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f));
  ground(engine, entity).path = file;
  CHECK(testing::saveWholeScene(engine, scene));
  engine.editing().beginCheckpoint();
  terrainBrush::Dab dab;
  dab.tool = terrainBrush::Tool::Raise;
  dab.center = glm::vec2(128.0f);
  dab.amount = 5000.0f;
  terrainBrush::apply(ground(engine, entity).edit(), dab);
  engine.editing().endCheckpoint();
  CHECK(engine.editing().canUndo());
  CHECK(testing::saveWholeScene(engine, scene));
  const float raised = *engine.terrainHeight(0.0f, 0.0f);
  CHECK(raised > 5.0f);
  engine.editing().undo();
  steps.step(6, [&engine, scene, file] {
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(99.0f), 0.0f, 0.01f);
    CHECK(testing::saveWholeScene(engine, scene));
    const auto read = TerrainData::read(file);
    CHECK(read && read->heights[read->at(128, 128)] == TerrainData::kFlat);
    engine.editing().redo();
  });
  steps.step(6, [&engine, raised, scene, file] {
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(99.0f), raised, 0.01f);
    std::filesystem::remove(scene);
    std::filesystem::remove(file);
  });
}

// What was sculpted and never saved comes back with an undo of deleting it, and by pasting it; odd sizes are put right
TEST_CASE(terrain_unsaved_survives_delete_and_paste) {
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f));
  addHill(ground(engine, entity), 20.0f);
  auto text = std::make_shared<std::string>(engine.getSceneSerializer().copyToJson(entity));
  engine.editing().beginCheckpoint();
  engine.entity(entity).destroy();
  engine.editing().endCheckpoint();
  steps.step(2, [&engine, text] {
    CHECK(!engine.find("Ground").valid());
    const auto pasted = engine.getSceneSerializer().pasteFromJson(*text);
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(0.0f), 20.0f, 0.01f);
    for (Entity each : pasted)
      engine.entity(each).destroy();
  });
  steps.step(2, [&engine] { engine.editing().undo(); });
  steps.step(2, [&engine, text] {
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(0.0f), 20.0f, 0.01f);
    engine.entity(engine.find("Ground").id()).destroy();
    std::string odd = *text;
    const auto replace = [&](const std::string &from, const std::string &to) {
      const size_t at = odd.find(from);
      CHECK(at != std::string::npos);
      if (at != std::string::npos)
        odd.replace(at, odd.find_first_of(",}\n", at + from.size()) - at, to);
    };
    replace("\"size\":", "\"size\": 1e39");
    replace("\"height\":", "\"height\": -5");
    for (Entity each : engine.getSceneSerializer().pasteFromJson(odd)) {
      CHECK(engine.get<Terrain>(each).size == 256.0f);
      CHECK(engine.get<Terrain>(each).height > 0.0f);
    }
  });
  steps.step(3, [] {});
}

// Solid: a ball rests on the hill's foot, then on the ground it is given instead; rays and navigation find it
TEST_CASE(terrain_physics) {
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f, 2.0f, 0.0f), 64.0f, 40.0f, 65);
  const Entity ball = engine.entities()
                          .create("Ball")
                          .withModel("models/sphere/sphere.obj", glm::vec3(20.0f, 6.0f, 5.0f))
                          .withComponent<RigidBody>()
                          .build();
  steps.step(120, [&engine, entity, ball] {
    const float radius = engine.get<Transform>(ball).position.y - 2.0f;
    CHECK(radius > 0.1f && radius < 2.0f);
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    const auto hit = physics.raycast(glm::vec3(-20.0f, 20.0f, 10.0f), glm::vec3(0, -1, 0), 100.0f);
    CHECK(hit && hit->entity == entity);
    CHECK(hit && std::abs(hit->point.y - 2.0f) < 0.02f);
    addHill(ground(engine, entity), 10.0f);
  });
  steps.step(12, [&engine, entity] {
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    // Where it is drawn, between the samples too (to what the two halves of a square differ)
    for (const glm::vec2 &at : {glm::vec2(0.0f), glm::vec2(2.3f, 1.6f), glm::vec2(-3.5f, 4.2f)}) {
      const auto hit = physics.raycast(glm::vec3(at.x, 30.0f, at.y), glm::vec3(0, -1, 0), 100.0f);
      CHECK(hit && std::abs(hit->point.y - *engine.terrainHeight(at.x, at.y)) < 0.15f);
    }
    auto &navigation = engine.getSystemManager().getSystem<NavigationSystem>();
    CHECK(navigation.build(glm::vec3(-32.0f, -5.0f, -32.0f), glm::vec3(32.0f, 20.0f, 32.0f)));
    CHECK(!navigation.findPath(glm::vec3(-25.0f, 2.0f, 0.0f), glm::vec3(25.0f, 2.0f, 0.0f)).empty());
    engine.entity(entity).destroy();
  });
  steps.step(12, [&engine] {
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    CHECK(!physics.raycast(glm::vec3(-20.0f, 20.0f, 10.0f), glm::vec3(0, -1, 0), 100.0f));
  });
}

// Painted, lit from where the sun is, with a hill that throws a shadow; picked with the mouse's ray
TEST_CASE(terrain_is_drawn) {
  engine.setWindowSize(640, 360);
  engine.graphics().setSsao(false);
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 200.0f, 80.0f, 129);
  Terrain &terrain = ground(engine, entity);
  terrain.layers[0].color = glm::vec3(0.2f, 0.7f, 0.2f);
  terrain.layers[1].color = glm::vec3(0.8f, 0.1f, 0.1f);
  addHill(terrain, 35.0f);
  for (int z = 0; z < 129; ++z) // the near half is the second layer
    for (int x = 0; x < 129; ++x)
      if (z > 90)
        terrain.data->weights[terrain.data->at(x, z)] = glm::u8vec4(0, 255, 0, 0);
  engine.entities()
      .create("Sun")
      .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
      .withLight(Light::directional(glm::normalize(glm::vec3(1.0f, -0.7f, 0.0f)), glm::vec3(1.0f), 2.0f))
      .build();
  look(engine, glm::vec3(0.0f, 110.0f, 0.1f), glm::vec3(0.0f));
  const std::string path = tempFile("terrain.bmp");
  steps.step(18, [&engine, path] { engine.captureScreenshot(path, 0.0f, false); });
  steps.step(18, [&engine, entity, path] {
    const glm::vec3 grass = pixelAt(path, 0.15f, 0.3f), dirt = pixelAt(path, 0.15f, 0.97f);
    CHECK(grass.y > grass.x * 1.5f && grass.y > 40.0f);
    CHECK(dirt.x > dirt.y * 1.5f);
    const glm::vec3 lit = pixelAt(path, 0.46f, 0.5f), dark = pixelAt(path, 0.56f, 0.5f),
                    shadow = pixelAt(path, 0.66f, 0.5f);
    CHECK(lit.y > dark.y * 1.5f);
    CHECK(grass.y > shadow.y * 1.5f); // flat ground beyond the hill
    const auto hit = engine.physics().raycastModels(glm::vec3(0.0f, 50.0f, 0.0f), glm::vec3(0, -1, 0));
    CHECK(hit && hit->entity == entity);
    CHECK(hit && std::abs(hit->distance - 15.0f) < 0.1f);
    engine.get<Camera>(engine.find("TestCamera").id())
        .lookAt(glm::vec3(0.0f, 10.0f, 90.0f), glm::vec3(0.0f, 5.0f, 0.0f));
  });
  steps.step(12, [&engine, entity] {
    CHECK(engine.getSystemManager().getSystem<RenderSystem>().terrains().squaresDrawn() > 0);
    engine.getComponentManager().addInPlace<Hidden>(entity);
  });
  steps.step(12,
             [&engine] { CHECK_EQ(engine.getSystemManager().getSystem<RenderSystem>().terrains().squaresDrawn(), 0); });
}

// Seen from far up, the same ground takes far fewer triangles; and none when it is behind
TEST_CASE(terrain_detail_goes_with_the_distance) {
  engine.graphics().setSsao(false);
  engine.setToggle(Toggle::Shadows, false);
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 1024.0f, 80.0f, 1025);
  addHill(ground(engine, entity), 30.0f);
  auto near = std::make_shared<int>(0);
  look(engine, glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(100.0f, 0.0f, 0.0f));
  steps.step(12, [&engine, near] {
    *near = statsOf(engine).triangles;
    CHECK(*near > 10000 && *near < 600000); // of two million
    look(engine, glm::vec3(0.0f, 900.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
  });
  steps.step(12, [&engine, near] {
    CHECK(statsOf(engine).triangles < *near / 2);
    CHECK(statsOf(engine).triangles > 1000);
    look(engine, glm::vec3(0.0f, 100.0f, 0.0f), glm::vec3(0.0f, 1000.0f, 1.0f));
  });
  steps.step(12,
             [&engine] { CHECK_EQ(engine.getSystemManager().getSystem<RenderSystem>().terrains().squaresDrawn(), 0); });
}

// The brush digs and fills; heights, rays, the file, another detail and an import go by the holes
TEST_CASE(terrain_holes_in_the_data) {
  Terrain terrain;
  terrain.size = 64.0f; // a unit between samples
  terrain.data = std::make_shared<TerrainData>(65);
  TerrainData &data = *terrain.data;
  const glm::vec3 origin(10.0f, 5.0f, -20.0f);
  const uint64_t whole = data.contentHash(), edit = data.edit;
  digAt(data, glm::vec2(20.0f), 3.0f, true); // nothing to fill
  CHECK_EQ(data.edit, edit);
  CHECK(data.holes.empty());
  digAt(data, glm::vec2(20.2f, 19.8f), 0.1f); // smaller than a square: the nearest sample
  CHECK_EQ(std::accumulate(data.holes.begin(), data.holes.end(), 0), 1);
  CHECK(data.isHole(20, 20));
  CHECK(data.changed == glm::ivec4(20, 20, 20, 20));
  CHECK_EQ(data.previousEdit, edit);
  CHECK(data.contentHash() != whole);
  // The six triangles around it, and no other: a square is halved from its first corner to its last
  const auto heightAt = [&](float x, float z) {
    return terrain::heightAt(terrain, origin, origin.x + x - 32.0f, origin.z + z - 32.0f);
  };
  for (const glm::vec2 &open : {glm::vec2(20.5f, 20.2f), glm::vec2(20.2f, 20.5f), glm::vec2(19.5f, 19.4f),
                                glm::vec2(19.4f, 19.5f), glm::vec2(20.3f, 19.5f), glm::vec2(19.5f, 20.3f)})
    CHECK(!heightAt(open.x, open.y));
  for (const glm::vec2 &solid : {glm::vec2(20.8f, 19.1f), glm::vec2(19.1f, 20.8f), glm::vec2(21.1f, 20.5f)})
    CHECK(heightAt(solid.x, solid.y).has_value());
  CHECK_NEAR(terrain::filledHeightAt(terrain, origin, origin.x - 12.0f, origin.z - 12.0f).value_or(0.0f), 5.0f, 0.01f);
  CHECK(terrain::isHoleAt(terrain, origin, origin.x - 12.0f, origin.z - 12.0f));
  CHECK(!terrain::isHoleAt(terrain, origin, origin.x + 500.0f, origin.z)); // beyond the sides is not a hole
  digAt(data, glm::vec2(20.0f), 1.0f, true);
  CHECK(data.holes.empty());
  CHECK_EQ(data.contentHash(), whole);
  digAt(data, glm::vec2(64.0f), 2.0f); // at the last corner
  CHECK(!terrain::heightAt(terrain, origin, origin.x + 32.0f, origin.z + 32.0f));
  digAt(data, glm::vec2(64.0f), 5.0f, true);

  // A ray goes through it, or stops there when holes count as filled; from under the ground it comes out of one, and
  // lands on a hill beyond
  digAt(data, glm::vec2(20.0f), 3.0f);
  const glm::vec3 above = origin + glm::vec3(-12.0f, 10.0f, -12.0f);
  CHECK(!terrain::raycast(terrain, origin, above, glm::vec3(0, -1, 0), 100.0f));
  const auto filled = terrain::raycast(terrain, origin, above, glm::vec3(0, -1, 0), 100.0f, true);
  CHECK(filled && std::abs(filled->distance - 10.0f) < 0.01f);
  CHECK(terrain::raycast(terrain, origin, above + glm::vec3(5, 0, 0), glm::vec3(0, -1, 0), 100.0f).has_value());
  for (int z = 0; z < 65; ++z)
    for (int x = 40; x < 65; ++x)
      data.heights[data.at(x, z)] = 65535; // a cliff
  const auto cliff = terrain::raycast(terrain, origin, origin + glm::vec3(-14.0f, -2.0f, -12.0f),
                                      glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f)), 100.0f);
  CHECK(cliff && cliff->point.x > origin.x + 7.0f && cliff->point.x < origin.x + 8.0f);

  const std::string file = tempFile("holes.terrain");
  CHECK(data.write(file));
  const auto read = TerrainData::read(file);
  CHECK(read && read->holes == data.holes && read->heights == data.heights && read->weights == data.weights);
  CHECK(read && read->contentHash() == data.contentHash());
  std::filesystem::resize_file(file, std::filesystem::file_size(file) - 1);
  CHECK(!TerrainData::read(file));
  TerrainData plain(65); // and one without any is written as it always was
  CHECK(plain.write(file));
  CHECK_EQ(std::filesystem::file_size(file), uintmax_t(12 + 65 * 65 * 6));
  std::filesystem::remove(file);

  // With more samples, the same places are open, all along the edges
  digAt(data, glm::vec2(30.0f, 25.0f), 0.1f);
  digAt(data, glm::vec2(0.0f, 50.0f), 2.0f);
  const auto openPlaces = [&] {
    std::vector<bool> open;
    for (float z = 0.03f; z < 64.0f; z += 0.23f)
      for (float x = 0.11f; x < 64.0f; x += 0.23f)
        open.push_back(!heightAt(x, z));
    return open;
  };
  const std::vector<bool> before = openPlaces();
  CHECK(std::count(before.begin(), before.end(), true) > 500);
  data.resample(257);
  CHECK(openPlaces() == before);
  data.resample(65);
  CHECK(openPlaces() == before);
  data.resample(129);
  CHECK_EQ(data.holes.size(), data.heights.size());
  CHECK(!terrain::heightAt(terrain, origin, origin.x - 12.0f, origin.z - 12.0f));
  CHECK(terrain::heightAt(terrain, origin, origin.x - 5.0f, origin.z - 12.0f).has_value());
  data.setHeights({0.5f, 0.5f, 0.5f, 0.5f}, 2, 2);
  CHECK(!terrain::heightAt(terrain, origin, origin.x - 12.0f, origin.z - 12.0f));
  digAt(data, glm::vec2(40.0f), 100.0f, true);
  digAt(data, glm::vec2(41.0f, 41.0f), 0.1f);
  data.resample(33); // which has no sample there
  CHECK(data.holes.empty());
  data.holes.assign(7, 1); // a game's mistake
  data.touch();
  CHECK_EQ(data.holes.size(), data.heights.size());
}

// The same place is open for the feet, the mouse and the scripts; things fall in, paths go around, and a filled one
// holds again
TEST_CASE(terrain_holes_are_open_for_everything) {
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(3.0f, 2.0f, -1.0f), 64.0f, 40.0f, 65);
  addHill(ground(engine, entity), 6.0f);
  // Two of them, one on the side of the hill; and a trench from side to side but for a bridge
  digAt(*ground(engine, entity).data, glm::vec2(20.0f, 44.0f), 3.3f);
  digAt(*ground(engine, entity).data, glm::vec2(35.0f, 30.0f), 2.6f);
  digAt(*ground(engine, entity).data, glm::vec2(60.0f, 64.0f), 2.0f); // at the last row
  for (int x = 0; x < 65; ++x)
    if (x < 50 || x > 54)
      digAt(*ground(engine, entity).data, glm::vec2(x, 8.0f), 1.5f);
  const auto ball = [&](const char *name, const glm::vec3 &at) {
    engine.entities().create(name).withModel("models/sphere/sphere.obj", at).withComponent<RigidBody>().build();
  };
  ball("Falls", glm::vec3(-9.0f, 8.0f, 11.0f));
  ball("Stays", glm::vec3(-20.0f, 8.0f, 20.0f));
  steps.step(150, [&engine] {
    CHECK(engine.get<Transform>(engine.find("Falls").id()).position.y < -3.0f);
    CHECK(engine.get<Transform>(engine.find("Stays").id()).position.y > 2.0f);
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    int open = 0, differ = 0, looks = 0;
    for (float z = -32.9f; z < 30.9f; z += 0.37f)
      for (float x = -28.9f; x < 34.9f; x += 0.37f) {
        const glm::vec3 from(x, 40.0f, z), down(0, -1, 0);
        const bool solid = engine.terrainHeight(x, z).has_value();
        open += solid ? 0 : 1;
        const auto hit = physics.raycast(from, down, 42.0f); // the ball that stays is ground enough
        differ += hit.has_value() == solid ? 0 : 1;
        const auto seen = engine.physics().raycastModels(from, down, 42.0f);
        looks += seen.has_value() == solid ? 0 : 1;
        CHECK_EQ(engine.terrainLayer(x, z) > 0, solid);
      }
    CHECK(open > 500);
    CHECK_EQ(differ, 0);
    CHECK_EQ(looks, 0);

    auto &navigation = engine.getSystemManager().getSystem<NavigationSystem>();
    CHECK(navigation.build(glm::vec3(-29.0f, -5.0f, -33.0f), glm::vec3(35.0f, 20.0f, 31.0f)));
    const auto path = navigation.findPath(glm::vec3(-20.0f, 2.0f, -30.0f), glm::vec3(-20.0f, 2.0f, 0.0f));
    CHECK(!path.empty());
    bool bridge = false;
    for (const glm::vec3 &point : path)
      bridge = bridge || (point.x > 20.0f && point.x < 26.0f);
    CHECK(bridge);

    digAt(ground(engine, engine.find("Ground").id()).edit(), glm::vec2(32.0f), 200.0f, true);
    CHECK(engine.terrainHeight(-9.0f, 11.0f).has_value());
  });
  steps.step(12, [&engine] {
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    CHECK(physics.raycast(glm::vec3(-9.0f, 20.0f, 11.0f), glm::vec3(0, -1, 0), 100.0f).has_value());
    digAt(ground(engine, engine.find("Ground").id()).edit(), glm::vec2(32.0f), 200.0f); // all of it
  });
  steps.step(12, [&engine] {
    auto &physics = engine.getSystemManager().getSystem<PhysicsSystem>();
    CHECK(!physics.raycast(glm::vec3(20.0f, 30.0f, 11.0f), glm::vec3(0, -1, 0), 29.0f));
    CHECK_EQ(engine.getSystemManager().getSystem<RenderSystem>().terrains().squaresDrawn(), 0);
  });
}

// A game digs: what slept there falls, the grass goes, the paths go around; and Stop has the ground as it was
TEST_CASE(terrain_is_dug_as_the_game_runs) {
  engine.getEntityManager().setCreatingRuntime(false); // of the scene, for Stop
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(3.0f, 2.0f, -1.0f), 64.0f, 40.0f, 65);
  engine.editing().createTerrain("Far below", glm::vec3(3.0f, -30.0f, -1.0f), 64.0f, 10.0f, 65);
  const Entity meadow = engine.entities().create("Meadow").withTransform(glm::vec3(0.0f)).build();
  std::vector<GrassData::Plant> plants;
  for (int i = 0; i < 400; ++i) {
    GrassData::Plant plant;
    plant.at = glm::vec3(i % 20 - 10, 2.0f, i / 20 - 10);
    plant.seed = static_cast<uint16_t>(i * 97);
    plants.push_back(plant);
  }
  plants.front().at = glm::vec3(0.0f, 3.5f, 0.0f); // on a rock
  engine.getComponentManager().addInPlace<Grass>(meadow).edit().add(plants);
  engine.entities()
      .create("Sleeps")
      .withModel("models/box/box.obj", glm::vec3(0.0f, 2.51f, 0.0f))
      .withComponent<RigidBody>()
      .build();
  steps.step(1, [&engine] { engine.editing().play(); });
  steps.step(240, [&engine, entity, meadow] {
    auto &navigation = engine.getSystemManager().getSystem<NavigationSystem>();
    CHECK(navigation.build(glm::vec3(-20.0f, -5.0f, -20.0f), glm::vec3(20.0f, 10.0f, 20.0f)));
    CHECK(engine.navigation().isWalkable(glm::vec3(0.0f, 2.0f, 6.0f)));
    CHECK(engine.get<Transform>(engine.find("Sleeps").id()).position.y > 2.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto &[place, radius] : {std::pair(glm::vec3(0.0f), 0.0f), std::pair(glm::vec3(0.0f), -1.0f),
                                        std::pair(glm::vec3(0.0f), nan), std::pair(glm::vec3(nan), 2.0f),
                                        std::pair(glm::vec3(0.0f, 0.0f, nan), 2.0f), std::pair(glm::vec3(500), 2.0f)})
      CHECK(!engine.digTerrain(place, radius));
    CHECK(!engine.fillTerrain(glm::vec3(0.0f), 5.0f)); // nothing is open
    CHECK(engine.get<Terrain>(entity).data->holes.empty());

    CHECK(engine.digTerrain(glm::vec3(0.0f, 1.0f, 0.0f), 4.0f));
    const uint64_t grassEdit = engine.get<Grass>(meadow).data->edit,
                   groundEdit = engine.get<Terrain>(entity).data->edit;
    CHECK(!engine.digTerrain(glm::vec3(0.0f, 1.0f, 0.0f), 4.0f)); // again: nothing is touched
    CHECK_EQ(engine.get<Grass>(meadow).data->edit, grassEdit);
    CHECK_EQ(engine.get<Terrain>(entity).data->edit, groundEdit);
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(0.0f), -30.0f, 0.01f); // not the one below
    CHECK(engine.terrainHeight(8.0f, 0.0f).value_or(0.0f) > 1.0f);
    int over = 0, rock = 0;
    engine.get<Grass>(meadow).data->visit(glm::vec3(-20), glm::vec3(20), [&](const GrassData::Plant &plant) {
      (plant.at.y > 3.0f ? rock : over) +=
          plant.at.y > 3.0f ||
          terrain::isHoleAt(engine.get<Terrain>(entity), glm::vec3(3, 2, -1), plant.at.x, plant.at.z);
    });
    CHECK_EQ(over, 0);
    CHECK_EQ(rock, 1);
    CHECK(engine.get<Grass>(meadow).data->count() < 370 && engine.get<Grass>(meadow).data->count() > 300);
  });
  steps.step(90, [&engine] {
    CHECK(engine.get<Transform>(engine.find("Sleeps").id()).position.y < -3.0f);
    CHECK(!engine.navigation().isWalkable(glm::vec3(0.0f, 2.0f, 0.0f)));
    CHECK(engine.navigation().isWalkable(glm::vec3(0.0f, 2.0f, 8.0f)));
    CHECK(engine.fillTerrain(glm::vec3(0.0f, 1.0f, 0.0f), 6.0f));
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(0.0f), 2.0f, 0.01f);
  });
  steps.step(60, [&engine] {
    CHECK(engine.navigation().isWalkable(glm::vec3(0.0f, 2.0f, 0.0f)));
    CHECK(engine.digTerrain(glm::vec3(0.0f, 1.0f, 0.0f), 4.0f));
    engine.editing().stop();
  });
  steps.step(5, [&engine] {
    CHECK_NEAR(engine.terrainHeight(0.0f, 0.0f).value_or(0.0f), 2.0f, 0.01f);
    CHECK_EQ(engine.get<Grass>(engine.find("Meadow").id()).data->count(), size_t(400));
  });
}

// Two side by side are dug across their seam; not one that is under them, nor one beside but far below
TEST_CASE(terrain_is_dug_across_a_seam) {
  engine.editing().createTerrain("Left", glm::vec3(-32.0f, 0.0f, 0.0f), 64.0f, 20.0f, 65);
  engine.editing().createTerrain("Right", glm::vec3(32.0f, 0.0f, 0.0f), 64.0f, 20.0f, 65);
  const Entity under = engine.editing().createTerrain("Under", glm::vec3(0.0f, -40.0f, 0.0f), 64.0f, 20.0f, 65);
  const Entity valley = engine.editing().createTerrain("Valley", glm::vec3(0.0f, -40.0f, 64.0f), 64.0f, 20.0f, 65);
  const auto open = [&engine](float x, float z) { return engine.terrainHeight(x, z).value_or(-99.0f) < -1.0f; };
  for (const float x : {-1.5f, 0.0f, 1.5f}) {
    CHECK(!open(1.0f, 0.0f) && !open(-1.0f, 0.0f));
    CHECK(engine.digTerrain(glm::vec3(x, 0.0f, 0.0f), 4.0f));
    CHECK(open(1.0f, 0.0f) && open(-1.0f, 0.0f) && open(x + 3.0f, 0.0f) && open(x - 3.0f, 0.0f));
    CHECK(!open(x + 6.0f, 0.0f) && !open(x - 6.0f, 0.0f));
    CHECK(engine.fillTerrain(glm::vec3(x, 0.0f, 0.0f), 6.0f));
  }
  CHECK(engine.digTerrain(glm::vec3(5.0f, 0.0f, 31.0f), 4.0f));
  CHECK(engine.digTerrain(glm::vec3(66.0f, 0.0f, 0.0f), 4.0f)); // from beyond the side
  CHECK(open(63.0f, 0.0f));
  CHECK(!engine.digTerrain(glm::vec3(70.0f, 0.0f, 0.0f), 4.0f));
  CHECK(engine.get<Terrain>(under).data->holes.empty() && engine.get<Terrain>(valley).data->holes.empty());
}

// What is seen is what is stood on, near and far, with every kind of pass; and the sun shines down it
TEST_CASE(terrain_holes_are_drawn_where_they_are) {
  engine.setWindowSize(640, 640);
  engine.graphics().setMsaa(0);
  engine.graphics().setAmbient(glm::vec3(1.0f), 0.5f); // the floor is red in the ground's shadow too
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 256.0f, 40.0f, 257);
  Terrain &terrain = ground(engine, entity);
  for (TerrainLayer &layer : terrain.layers)
    layer.color = glm::vec3(0.1f, 0.8f, 0.1f);
  digAt(*terrain.data, glm::vec2(128.0f), 9.3f);
  digAt(*terrain.data, glm::vec2(150.0f, 120.0f), 0.1f);
  digAt(*terrain.data, glm::vec2(110.0f, 140.0f), 4.0f);
  engine.getComponentManager().forEachComponent<Skybox>([](Entity, Skybox &sky) { sky.ssrEnabled = true; });
  engine.create("Below", Desc("box").at(0, -6, 0).size(250, 1, 250).color(1, 0, 0));
  engine.entities()
      .create("Sun")
      .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
      .withLight(Light::directional(glm::normalize(glm::vec3(0.02f, -1.0f, 0.0f)), glm::vec3(1.0f), 2.0f))
      .build();
  struct View {
    float up;
    bool ssao = false; // the depth first
    bool ssr = false;  // and what the reflections want to know
    bool dig = false;  // one more, once the others were drawn: only its samples are sent
  };
  for (const View &view :
       {View{60.0f}, View{60.0f, true}, View{60.0f, true, true}, View{60.0f, false, false, true}, View{420.0f}}) {
    steps.step(1, [&engine, view] {
      if (view.dig) {
        digAt(ground(engine, engine.find("Ground").id()).edit(), glm::vec2(108.0f, 118.0f), 3.2f);
        digAt(ground(engine, engine.find("Ground").id()).edit(), glm::vec2(110.0f, 140.0f), 6.0f, true);
      }
      engine.graphics().setSsao(view.ssao);
      engine.graphics().setSsr(view.ssr);
      look(engine, glm::vec3(0.0f, view.up, 0.01f), glm::vec3(0.0f));
    });
    const std::string path = tempFile("holes" + std::to_string(static_cast<int>(view.up)) + ".bmp");
    steps.step(5, [&engine, path, view] {
      const auto &terrains = engine.getSystemManager().getSystem<RenderSystem>().terrains();
      CHECK(terrains.cutSquaresDrawn() > 0);
      CHECK(!view.ssr || engine.getSystemManager().getSystem<RenderSystem>().sceneShaders().isCompiled(
                             SceneShader::TerrainPrepassHoles));
      CHECK(view.up > 100.0f || terrains.cutSquaresDrawn() < terrains.squaresDrawn()); // from afar, one square
      engine.captureScreenshot(path, 0.0f, false);
    });
    steps.step(3, [&engine, path] {
      const Picture picture = readPicture(path);
      int open = 0, solid = 0, differ = 0;
      const int apart = std::max(picture.width / 160, 1);
      for (int py = apart; py < picture.height; py += apart)
        for (int px = apart; px < picture.width; px += apart) {
          // Where the ground is seen, with none of its edges within a pixel and a half
          const auto groundAt = [&](float x, float y) -> std::optional<bool> {
            const auto ray = engine.screenRay(glm::vec2(x, y) / static_cast<float>(picture.width) * 640.0f);
            if (!ray || ray->direction.y > -0.1f)
              return std::nullopt;
            const glm::vec3 at = ray->origin + ray->direction * (ray->origin.y / -ray->direction.y);
            if (std::abs(at.x) > 120.0f || std::abs(at.z) > 120.0f)
              return std::nullopt;
            return !engine.terrainHeight(at.x, at.z);
          };
          const auto here = groundAt(px + 0.5f, py + 0.5f);
          bool sure = here.has_value();
          for (const glm::vec2 &off :
               {glm::vec2(1.5f, 0), glm::vec2(-1.5f, 0), glm::vec2(0, 1.5f), glm::vec2(0, -1.5f)})
            sure = sure && groundAt(px + 0.5f + off.x, py + 0.5f + off.y) == here;
          if (!sure)
            continue;
          const glm::vec3 color = picture.pixels[static_cast<size_t>(py) * picture.width + px];
          (*here ? open : solid) += 1;
          differ += (color.x > color.y) == *here ? 0 : 1;
        }
      printf("[terrain] %d places open, %d solid, %d differ\n", open, solid, differ);
      CHECK(open > 10 && solid > 1000);
      CHECK_EQ(differ, 0);
    });
  }
  // The floor under the middle of the hole has the sun, and beside it the ground's shadow
  steps.step(1, [&engine] {
    engine.graphics().setAmbient(glm::vec3(0.0f), 0.0f);
    look(engine, glm::vec3(0.0f, -1.5f, 24.0f), glm::vec3(0.0f, -5.5f, 0.0f));
  });
  const std::string path = tempFile("holes_below.bmp");
  steps.step(5, [&engine, path] { engine.captureScreenshot(path, 0.0f, false); });
  steps.step(3, [&engine, path] {
    const Picture picture = readPicture(path);
    const float lit = picture.brightness(0.5f, 0.5f), dark = picture.brightness(0.5f, 0.8f);
    printf("[terrain] under the hole %.0f, beside it %.0f\n", lit, dark);
    CHECK(lit > dark * 1.5f + 10.0f);
    digAt(ground(engine, engine.find("Ground").id()).edit(), glm::vec2(128.0f), 200.0f, true);
    look(engine, glm::vec3(0.0f, 60.0f, 0.01f), glm::vec3(0.0f));
  });
  steps.step(
      3, [&engine] { CHECK_EQ(engine.getSystemManager().getSystem<RenderSystem>().terrains().cutSquaresDrawn(), 0); });
}

// A bake too: with a hole over them, the points under the ground get the sky's light. Few samples and many
TEST_CASE(terrain_holes_let_baked_light_in) {
  const std::string file = tempFile("holes.lightprobes");
  engine.graphics().setSkyColor(glm::vec3(1.0f));
  const Entity entity = engine.editing().createTerrain("Ground", glm::vec3(0.0f), 64.0f, 40.0f, 257);
  engine.create("Below", Desc("box").at(0, -8, 0).size(64, 1, 64).color(1, 1, 1));
  engine.get<Model>(engine.find("Below").id()).staticMode = StaticMode::Yes;
  const Entity probes = engine.entities()
                            .create("Volume")
                            .withTransform(glm::vec3(0.0f, -4.0f, 0.0f))
                            .withComponent<LightProbeVolume>()
                            .build();
  LightProbeVolume &volume = engine.get<LightProbeVolume>(probes);
  volume.size = glm::vec3(4.0f, 4.0f, 4.0f);
  volume.spacing = 2.0f;
  volume.bakedPath = file;
  const auto baked = [&engine, probes]() {
    CHECK_EQ(engine.bakeLighting(), 1);
    const LightProbeData *data = engine.getSystemManager().getSystem<RenderSystem>().lightProbes().data(probes);
    CHECK(data && !data->points.empty());
    float total = 0.0f;
    if (data)
      for (const LightProbeData::Point &point : data->points)
        total += point[0].y / static_cast<float>(data->points.size());
    return total;
  };
  steps.step(3, [&engine, entity, baked] {
    const float closed = baked();
    digAt(ground(engine, entity).edit(), glm::vec2(128.0f), 24.0f);
    const float open = baked();
    printf("[terrain] baked under it: %.4f closed, %.4f open\n", closed, open);
    CHECK(open > closed + 0.02f && open > closed * 2.0f);
  });
}

// One that does not compile only leaves something out of the picture
TEST_CASE(scene_shaders_all_compile) {
  SceneShaders shaders;
  for (int which = 0; which < static_cast<int>(SceneShader::Count); ++which)
    if (!shaders.get(static_cast<SceneShader>(which)).isValid()) {
      printf("[scene shaders] number %d\n", which);
      CHECK(false);
    }
}
