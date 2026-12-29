// Lights as in other engines: placed and aimed by their entity (local direction and offset, turned with the entity and
// with the parent it follows), a range, no per-light ambient; and the migration of scene files of format 1.

#include "components/camera.h"
#include "components/cubemap.h"
#include "components/light.h"
#include "components/lightPlacement.h"
#include "components/transform.h"
#include "describe.h"
#include "engine/engine.h"
#include "foundation/config.h"
#include "gpu/gpu.h"
#include "picture.h"
#include "rendering/clusteredLights.h"
#include "systems/app/cameraSystem.h"
#include "systems/render/lightSystem.h"
#include "systems/render/renderHelpers.h"
#include "systems/render/renderSystem.h"
#include "systems/scene/transformSystem.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <random>
#include <vector>

namespace {
LightSystem &lightsOf(Engine &engine) { return engine.getSystemManager().getSystem<LightSystem>(); }

struct Shot {
  int width = 0, height = 0;
  std::vector<glm::vec3> pixels;
  glm::mat4 viewProjection{1.0f};

  glm::vec3 at(const glm::vec3 &world) const {
    const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    const int x = std::clamp(static_cast<int>((ndc.x * 0.5f + 0.5f) * width), 0, width - 1);
    const int y = std::clamp(static_cast<int>((1.0f - (ndc.y * 0.5f + 0.5f)) * height), 0, height - 1);
    return pixels[static_cast<size_t>(y) * width + x];
  }
};

float brightness(const glm::vec3 &color) { return color.x + color.y + color.z; }

Shot readShot(Engine &engine, const std::string &bmpPath) {
  Shot shot;
  SDL_Surface *loaded = SDL_LoadBMP(bmpPath.c_str());
  if (!loaded) {
    testing::context().fail("cannot read the screenshot " + bmpPath);
    return shot;
  }
  SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (!rgba)
    return shot;
  shot.width = rgba->w;
  shot.height = rgba->h;
  for (int y = 0; y < rgba->h; ++y)
    for (int x = 0; x < rgba->w; ++x) {
      const uint8_t *pixel = static_cast<const uint8_t *>(rgba->pixels) + y * rgba->pitch + x * 4;
      shot.pixels.emplace_back(pixel[0], pixel[1], pixel[2]);
    }
  SDL_DestroySurface(rgba);
  Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
  auto &cameras = engine.getSystemManager().getSystem<CameraSystem>();
  shot.viewProjection = cameras.getProjectionMatrix(camera) * cameras.getViewMatrix(camera);
  return shot;
}

void aimCamera(Engine &engine, const glm::vec3 &from, const glm::vec3 &target) {
  engine.get<Camera>(engine.find("TestCamera").id()).lookAt(from, target);
}

void makeFloor(Engine &engine) {
  engine.create("Floor", Desc("box").at(0, -0.1f, 0).size(100, 0.2f, 100).color(0.8f, 0.8f, 0.8f));
}

glm::vec3 rotated(const glm::vec3 &degrees, const glm::vec3 &vector) {
  Transform transform;
  transform.rotation = degrees;
  return glm::mat3(TransformSystem::calculateModelMatrix(transform)) * vector;
}

glm::vec3 directionOf(const shaders::LightData &light) { return -light.toLight; }
glm::vec3 positionOf(const shaders::LightData &light) { return light.position; }

void waitForScene(testing::Steps &steps, Engine &engine) {
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
}

Entity entityNamed(Engine &engine, const char *name) { return engine.find(name).id(); }
} // namespace

TEST_CASE(light_world_values_turn_with_the_entity) {
  // The offset and the direction are local: the world values are R * local (+ the position for the offset), R the
  // Transform's rotation in the engine's Euler order
  Light spot = Light::spot(glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f), 1.0f, 10.0f, 20.0f);
  spot.position = glm::vec3(0.0f, 0.0f, -2.0f);
  const glm::vec3 degrees(20.0f, 90.0f, -35.0f);
  Transform transform(glm::vec3(1.0f, 2.0f, 3.0f), degrees, glm::vec3(2.0f, 3.0f, 4.0f)); // scale does not matter
  const glm::vec3 direction = lightWorldDirection(spot, &transform);
  const glm::vec3 position = lightWorldPosition(spot, &transform);
  CHECK(testing::isNear(direction, rotated(degrees, glm::vec3(0.0f, 0.0f, -1.0f)), 1e-5f));
  CHECK(testing::isNear(position, glm::vec3(1.0f, 2.0f, 3.0f) + rotated(degrees, glm::vec3(0.0f, 0.0f, -2.0f)), 1e-5f));
  // Unturned: the local values are the world ones; a quarter turn about Y takes -Z to -X
  Transform plain(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.0f), glm::vec3(1.0f));
  CHECK(testing::isNear(lightWorldDirection(spot, &plain), glm::vec3(0.0f, 0.0f, -1.0f), 1e-6f));
  Transform quarter(glm::vec3(0.0f), glm::vec3(0.0f, 90.0f, 0.0f), glm::vec3(1.0f));
  CHECK(testing::isNear(lightWorldDirection(spot, &quarter), glm::vec3(-1.0f, 0.0f, 0.0f), 1e-5f));
  CHECK(testing::isNear(lightWorldPosition(spot, &quarter), glm::vec3(-2.0f, 0.0f, 0.0f), 1e-5f));
  // Without a Transform they are the local values
  CHECK(testing::isNear(lightWorldDirection(spot, nullptr), glm::vec3(0.0f, 0.0f, -1.0f), 1e-6f));
  CHECK(testing::isNear(lightWorldPosition(spot, nullptr), glm::vec3(0.0f, 0.0f, -2.0f), 1e-6f));
}

TEST_CASE(light_directional_follows_the_entity_rotation) {
  const auto sun = std::make_shared<Entity>(-1);
  steps.step(0, [&engine, sun]() {
    // The default direction is straight down; the entity is turned 90 degrees about X: down becomes -Z
    *sun = engine.entities()
               .create("Sun")
               .withTransform(glm::vec3(0.0f), glm::vec3(90.0f, 0.0f, 0.0f))
               .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f)))
               .build();
  });
  steps.step(3, [&engine, sun]() {
    const auto &directional = lightsOf(engine).directionalLights();
    CHECK_EQ(int(directional.size()), 1);
    if (directional.empty())
      return;
    CHECK(testing::isNear(directionOf(directional[0]), glm::vec3(0.0f, 0.0f, -1.0f), 1e-5f));
    // Turned again, the light follows the next frame
    engine.get<Transform>(*sun).rotation = glm::vec3(0.0f, 0.0f, 90.0f);
  });
  steps.step(3, [&engine]() {
    const auto &directional = lightsOf(engine).directionalLights();
    CHECK_EQ(int(directional.size()), 1);
    if (!directional.empty())
      CHECK(testing::isNear(directionOf(directional[0]), glm::vec3(1.0f, 0.0f, 0.0f), 1e-5f));
  });
}

TEST_CASE(light_offset_position_is_rotated) {
  steps.step(0, [&engine]() {
    Light lamp = Light::point(glm::vec3(1.0f), 1.0f).withRange(30.0f);
    lamp.position = glm::vec3(0.0f, 0.0f, -2.0f);
    engine.entities()
        .create("Lamp")
        .withTransform(glm::vec3(5.0f, 3.0f, 0.0f), glm::vec3(0.0f, 90.0f, 0.0f))
        .withLight(lamp)
        .build();
    aimCamera(engine, glm::vec3(5.0f, 3.0f, 10.0f), glm::vec3(5.0f, 3.0f, 0.0f));
  });
  steps.step(3, [&engine]() {
    const auto &lights = lightsOf(engine).clusterLights();
    CHECK_EQ(int(lights.size()), 1);
    if (!lights.empty())
      CHECK(testing::isNear(positionOf(lights[0]), glm::vec3(3.0f, 3.0f, 0.0f), 1e-4f)); // -Z turned to -X
  });
}

TEST_CASE(light_spot_on_a_child_turns_with_its_parent) {
  const auto parent = std::make_shared<Entity>(-1);
  const std::string dir = testing::tempDir("light_child");
  const auto before = std::make_shared<Shot>();
  const auto after = std::make_shared<Shot>();
  steps.step(0, [&engine, parent]() {
    makeFloor(engine);
    *parent = engine.entities().create("Pivot").withTransform(glm::vec3(0.0f, 5.0f, 0.0f)).build();
    // A torch on the pivot: local direction down, a wide cone, reaching the floor 5 units below
    engine.entities()
        .create("Torch")
        .withTransform(glm::vec3(0.0f, 5.0f, 0.0f))
        .withParent(*parent)
        .withLight(Light::spot(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f), 6.0f, 12.0f, 16.0f).withRange(100.0f))
        .build();
    aimCamera(engine, glm::vec3(0.0f, 45.0f, 25.0f), glm::vec3(0.0f, 0.0f, -4.0f));
  });
  steps.step(3, [&engine, dir]() {
    const auto &lights = lightsOf(engine).clusterLights();
    CHECK_EQ(int(lights.size()), 1);
    if (!lights.empty())
      CHECK(testing::isNear(directionOf(lights[0]), glm::vec3(0.0f, -1.0f, 0.0f), 1e-5f));
    engine.captureScreenshot(dir + "/before.bmp", 0.0f, false);
  });
  steps.step(2, [&engine, dir, before, parent]() {
    *before = readShot(engine, dir + "/before.bmp");
    // The parent leans 60 degrees about X: the torch's down becomes (0, -cos 60, -sin 60) and the pool of light moves
    // to z = -5 tan 60 = -8.66 on the floor
    engine.get<Transform>(*parent).rotation = glm::vec3(60.0f, 0.0f, 0.0f);
  });
  steps.step(3, [&engine, dir]() {
    const auto &lights = lightsOf(engine).clusterLights();
    CHECK_EQ(int(lights.size()), 1);
    if (!lights.empty())
      CHECK(testing::isNear(directionOf(lights[0]), glm::vec3(0.0f, -0.5f, -0.866025f), 1e-4f));
    engine.captureScreenshot(dir + "/after.bmp", 0.0f, false);
  });
  steps.step(2, [&engine, dir, before, after]() {
    *after = readShot(engine, dir + "/after.bmp");
    CHECK(!before->pixels.empty() && !after->pixels.empty());
    if (before->pixels.empty() || after->pixels.empty())
      return;
    const glm::vec3 below(0.0f, 0.0f, 0.0f), moved(0.0f, 0.0f, -8.66f);
    CHECK(brightness(before->at(below)) > 100.0f);
    CHECK(brightness(before->at(moved)) < 5.0f);
    CHECK(brightness(after->at(below)) < 5.0f);
    CHECK(brightness(after->at(moved)) > 100.0f);
  });
}

TEST_CASE(light_sun_shadow_follows_the_entity_rotation) {
  const std::string dir = testing::tempDir("light_sun_shadow");
  const auto shot = std::make_shared<Shot>();
  steps.step(0, [&engine]() {
    makeFloor(engine);
    // Wide enough to be many texels across in the far cascade this view uses: a thin one is only a few there, and the
    // 3x3 filter then reaches past its shadow's edge (by a texel more or less depending on how the platform rounds the
    // cascade onto its texel grid: half lit on Linux, black on macOS, with the same shadow map)
    engine.create("Pillar", Desc("box").at(0, 2.0f, 0).size(1, 4, 3).color(0.8f, 0.8f, 0.8f));
    // Straight down turned 45 degrees about Z: the light travels along (sin 45, -cos 45, 0), so the pillar's shadow
    // falls to +X. No other light, no ambient: shadow is black.
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 45.0f))
        .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f)))
        .build();
    aimCamera(engine, glm::vec3(0.0f, 40.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  });
  steps.step(4, [&engine, dir]() { engine.captureScreenshot(dir + "/sun.bmp", 0.0f, false); });
  steps.step(2, [&engine, dir, shot]() {
    *shot = readShot(engine, dir + "/sun.bmp");
    CHECK(!shot->pixels.empty());
    if (shot->pixels.empty())
      return;
    // The shadow falls to +X, black, and not to the side
    const float lit = brightness(shot->at(glm::vec3(-4.0f, 0.0f, 0.0f)));
    CHECK(lit > 100.0f);                                                    // lit on the side the light comes from
    CHECK(brightness(shot->at(glm::vec3(2.5f, 0.0f, 0.0f))) < lit * 0.05f); // in the pillar's shadow, to +X
    CHECK(brightness(shot->at(glm::vec3(0.0f, 0.0f, 3.0f))) > lit * 0.9f);  // and not to the side
  });
}

TEST_CASE(light_range_lights_inside_and_nothing_beyond) {
  const std::string dir = testing::tempDir("light_range");
  const auto shot = std::make_shared<Shot>();
  steps.step(0, [&engine]() {
    makeFloor(engine);
    engine.entities()
        .create("Lamp")
        .withTransform(glm::vec3(0.0f, 0.5f, 0.0f))
        .withLight(Light::point(glm::vec3(1.0f), 3.0f).withRange(24.0f))
        .build();
    aimCamera(engine, glm::vec3(0.0f, 45.0f, 25.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  });
  steps.step(3, [&engine, dir]() { engine.captureScreenshot(dir + "/range.bmp", 0.0f, false); });
  steps.step(2, [&engine, dir, shot]() {
    *shot = readShot(engine, dir + "/range.bmp");
    CHECK(!shot->pixels.empty());
    if (shot->pixels.empty())
      return;
    CHECK(brightness(shot->at(glm::vec3(0.0f, 0.0f, 0.0f))) > 100.0f);
    CHECK(brightness(shot->at(glm::vec3(3.0f, 0.0f, 0.0f))) > 20.0f);
    CHECK_EQ(brightness(shot->at(glm::vec3(24.5f, 0.0f, 0.0f))), 0.0f); // beyond the range: exactly nothing
    CHECK_EQ(brightness(shot->at(glm::vec3(0.0f, 0.0f, -25.0f))), 0.0f);
    // Inside the range but far from the light (x = 11): fainter than near it
    CHECK(brightness(shot->at(glm::vec3(11.0f, 0.0f, 0.0f))) < brightness(shot->at(glm::vec3(3.0f, 0.0f, 0.0f))));
  });
}

TEST_CASE(light_default_range_and_with_range) {
  const Light light = Light::point();
  CHECK(light.range > 0.0f);
  CHECK_EQ(Light::point().withRange(7.5f).range, 7.5f);
  CHECK_EQ(Light::spot(glm::vec3(0, -1, 0), glm::vec3(1), 1.0f, 10.0f, 20.0f).withRange(3.0f).withShadows(9.0f).range,
           3.0f);
  // Zero range reaches nowhere: no light is uploaded
  // (checked below with the scene's lights)
}

TEST_CASE(light_zero_range_is_not_uploaded) {
  steps.step(0, [&engine]() {
    engine.entities()
        .create("Dead")
        .withTransform(glm::vec3(0.0f, 2.0f, 0.0f))
        .withLight(Light::point().withRange(0.0f))
        .build();
    engine.entities()
        .create("Live")
        .withTransform(glm::vec3(0.0f, 2.0f, -3.0f))
        .withLight(Light::point().withRange(10.0f))
        .build();
    aimCamera(engine, glm::vec3(0.0f, 5.0f, 10.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  });
  steps.step(3, [&engine]() { CHECK_EQ(int(lightsOf(engine).clusterLights().size()), 1); });
}

TEST_CASE(light_legacy_scene_is_converted_exactly) {
  const std::string file = "../tests/fixtures/scenes/legacy_lights_v1.json";
  engine.loadScene(file);
  waitForScene(steps, engine);
  steps.step(1, [&engine]() {
    auto &components = engine.getComponentManager();

    // The spot: old world values were direction (0.2, -1, 0.5) and offset (0.5, 1, -2), the entity's rotation ignored
    const Entity spot = entityNamed(engine, "Turned Spot");
    CHECK(spot != -1);
    const Light &light = components.get<Light>(spot);
    const Transform &transform = components.get<Transform>(spot);
    CHECK(testing::isNear(lightWorldDirection(light, &transform), glm::vec3(0.2f, -1.0f, 0.5f), 1e-4f));
    CHECK(testing::isNear(lightWorldPosition(light, &transform),
                          glm::vec3(1.0f, 2.0f, 3.0f) + glm::vec3(0.5f, 1.0f, -2.0f), 1e-4f));
    // The range: what the old constants (1, 0.14, 0.07) and brightness 1 * (2 + 0.1) reached
    CHECK_NEAR(light.range, lightRange(1.0f, 0.14f, 0.07f, 2.1f), 1e-3f);
    CHECK(light.range > 0.0f);

    // The sun on a turned entity: its world direction is the old one
    const Entity turnedSun = entityNamed(engine, "Turned Sun");
    CHECK(testing::isNear(lightWorldDirection(components.get<Light>(turnedSun), &components.get<Transform>(turnedSun)),
                          glm::vec3(-0.4f, -1.0f, -0.6f), 1e-4f));

    // The lamp has the default attenuation and ambient (the file does not say): the range of 1 * ... (3 + 0.2)
    CHECK_NEAR(components.get<Light>(entityNamed(engine, "Lamp")).range, lightRange(1.0f, 0.09f, 0.032f, 3.2f), 1e-3f);

    // The suns' ambient went into the scene's (there was no Skybox: one was added)
    const Entity sky = entityNamed(engine, "Sky");
    CHECK(sky != -1);
    const glm::vec3 expected = glm::pow(glm::vec3(1.0f, 0.8f, 0.6f), glm::vec3(2.2f)) * 0.3f +
                               glm::pow(glm::vec3(0.6f, 0.7f, 1.0f), glm::vec3(2.2f)) * 0.1f;
    const glm::vec3 actual =
        glm::pow(engine.graphics().ambientColor(), glm::vec3(2.2f)) * engine.graphics().ambientIntensity();
    CHECK(testing::isNear(actual, expected, 1e-4f));
  });
  // Saving writes the new format: version 2, a range and no ambient, constant, linear or quadratic
  const std::string saved = testing::tempDir("light_legacy") + "/saved.json";
  steps.step(0, [&engine, saved]() { CHECK(testing::saveWholeScene(engine, saved)); });
  steps.step(1, [saved]() {
    std::ifstream in(saved);
    const nlohmann::json scene = nlohmann::json::parse(in, nullptr, false);
    CHECK(!scene.is_discarded());
    if (scene.is_discarded())
      return;
    CHECK_EQ(scene.value("version", 0), 4); // the current format
    int lights = 0;
    for (const auto &entity : scene["entities"]) {
      if (!entity["components"].contains("Light"))
        continue;
      ++lights;
      const auto &light = entity["components"]["Light"];
      CHECK(light.contains("range"));
      CHECK(!light.contains("ambient") && !light.contains("constant") && !light.contains("linear") &&
            !light.contains("quadratic"));
    }
    CHECK_EQ(lights, 4);
  });
}

TEST_CASE(light_legacy_scene_with_a_sky_adds_to_its_ambient) {
  engine.loadScene("../tests/fixtures/scenes/legacy_lights_sky_v1.json");
  waitForScene(steps, engine);
  steps.step(1, [&engine]() {
    // The Skybox's own ambient (0.5, 0.6, 0.8) * 0.1 plus the sun's: its color * 0.2, both in linear
    const glm::vec3 expected = glm::pow(glm::vec3(0.5f, 0.6f, 0.8f), glm::vec3(2.2f)) * 0.1f +
                               glm::pow(glm::vec3(1.0f, 0.9f, 0.8f), glm::vec3(2.2f)) * 0.2f;
    const glm::vec3 actual =
        glm::pow(engine.graphics().ambientColor(), glm::vec3(2.2f)) * engine.graphics().ambientIntensity();
    CHECK(testing::isNear(actual, expected, 1e-4f));
    int skies = 0;
    engine.getComponentManager().forEachComponent<Skybox>([&skies](Entity, Skybox &) { ++skies; });
    CHECK_EQ(skies, 1); // no second one
    CHECK(testing::isNear(engine.graphics().skyColor(), glm::vec3(0.3f, 0.4f, 0.5f),
                          1e-6f)); // the sky itself is untouched
  });
}

TEST_CASE(light_current_scenes_load_unchanged) {
  // A scene saved now is already format 2: loading it again converts nothing (the values come back as they were)
  const std::string file = testing::tempDir("light_current") + "/current.json";
  steps.step(0, [&engine, file]() {
    Light spot =
        Light::spot(glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f, 0.5f, 0.25f), 4.0f, 10.0f, 20.0f).withRange(33.0f);
    spot.position = glm::vec3(0.25f, 0.5f, -0.75f);
    engine.entities()
        .create("Spot")
        .withTransform(glm::vec3(1.0f), glm::vec3(0.0f, 70.0f, 0.0f))
        .withLight(spot)
        .build();
    CHECK(testing::saveWholeScene(engine, file));
    engine.loadScene(file);
  });
  waitForScene(steps, engine);
  steps.step(1, [&engine]() {
    const Entity entity = entityNamed(engine, "Spot");
    CHECK(entity != -1);
    const Light &light = engine.get<Light>(entity);
    CHECK_NEAR(light.range, 33.0f, 1e-4f);
    CHECK(testing::isNear(light.direction, glm::vec3(0.0f, 0.0f, -1.0f), 1e-5f));
    CHECK(testing::isNear(light.position, glm::vec3(0.25f, 0.5f, -0.75f), 1e-5f));
  });
}

// An area's sun turns the shadow with the lighting, not the lighting alone
TEST_CASE(light_area_sun_turns_the_shadow_too) {
  const std::string dir = testing::tempDir("light_area_sun_shadow");
  steps.step(0, [&engine]() {
    makeFloor(engine);
    engine.create("Pillar", Desc("box").at(0, 2.0f, 0).size(1, 4, 3).color(0.8f, 0.8f, 0.8f));
    // The scene's sun casts to -X; the area's, to +X
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -45.0f))
        .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f)))
        .build();
    aimCamera(engine, glm::vec3(0.0f, 40.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.0f));
    SceneArea area;
    area.scene = "nowhere.json";
    area.load = AreaLoadMode::Script;
    area.hasBounds = true;
    area.min = glm::vec3(-100.0f);
    area.max = glm::vec3(100.0f);
    area.environment.enabled = true;
    area.environment.overrideSun = true;
    area.environment.sunDirection = glm::vec3(1.0f, -1.0f, 0.0f);
    EntityManager &entities = engine.getEntityManager();
    SceneWorld world;
    world.areas = {area};
    entities.setSceneWorld(entities.openScene("", ""), world);
  });
  steps.step(4, [&engine, dir]() { engine.captureScreenshot(dir + "/sun.bmp", 0.0f, false); });
  steps.step(2, [&engine, dir]() {
    CHECK_NEAR(engine.getSystemManager().getSystem<RenderSystem>().areaEnvironment().sunWeight, 1.0f, 1e-4f);
    const Shot shot = readShot(engine, dir + "/sun.bmp");
    if (shot.pixels.empty())
      return;
    const float lit = brightness(shot.at(glm::vec3(-4.0f, 0.0f, 0.0f)));
    CHECK(lit > 100.0f);
    CHECK(brightness(shot.at(glm::vec3(2.5f, 0.0f, 0.0f))) < lit * 0.05f);
    CHECK(brightness(shot.at(glm::vec3(-2.5f, 0.0f, 0.0f))) > lit * 0.9f);
  });
}

// The sun's shadows are kept, tile by tile, as the camera walks and turns: what is seen is the same as if they were all
// drawn anew, with little drawn in each frame; and so it is with something moving through them
TEST_CASE(light_sun_shadows_are_kept_as_the_camera_moves) {
  const std::string dir = testing::tempDir("walking_shadows");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto most = std::make_shared<int>(0);
  const auto walk = [&engine](int frame) {
    // Far enough for every map to have gone around its texture, and across the world's middle
    const float x = -60.0f + 1.5f * static_cast<float>(frame), turn = 0.03f * static_cast<float>(frame);
    engine.get<Camera>(engine.find("TestCamera").id())
        .lookAt(glm::vec3(x, 5.0f, 3.0f), glm::vec3(x + 10.0f * std::cos(turn), 1.0f, 3.0f + 10.0f * std::sin(turn)));
    engine.get<Transform>(engine.find("Mover").id()).position =
        glm::vec3(x + 6.0f * std::cos(turn), 1.0f, 3.0f + 6.0f * std::sin(turn));
  };
  steps.step(0, [&engine, walk]() {
    engine.setWindowSize(640, 360);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.3f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(400, 1, 400));
    std::mt19937 random(5);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    for (int i = 0; i < 260; ++i) {
      const float x = -110.0f + 220.0f * unit(random), z = -50.0f + 100.0f * unit(random);
      engine.create("Pillar", Desc("models/box/box.obj").at(x, 2, z).size(0.6f, 4, 0.6f));
    }
    engine.create("Mover", Desc("models/sphere/sphere.obj"));
    walk(0);
  });
  steps.step(2, [&render]() { render.setLazyShadows(true); });
  for (int frame = 1; frame <= 80; ++frame)
    steps.step(1, [&engine, &render, walk, most, dir, frame]() {
      if (frame > 4)
        *most = std::max(*most, render.getShadowTriangles());
      walk(frame);
      if (frame % 20 == 0)
        engine.captureScreenshot(dir + "/kept" + std::to_string(frame) + ".bmp");
    });
  steps.step(1, [&render]() { render.setLazyShadows(false); });
  for (int frame = 20; frame <= 80; frame += 20) {
    steps.step(1, [walk, frame]() { walk(frame); });
    steps.step(1, [&engine, &render, dir, frame]() {
      render.resetCaches();
      engine.captureScreenshot(dir + "/anew" + std::to_string(frame) + ".bmp");
    });
  }
  steps.step(1, [&engine, dir, most]() {
    CHECK(*most > 0);
    for (int frame = 20; frame <= 80; frame += 20) {
      const Shot kept = readShot(engine, dir + "/kept" + std::to_string(frame) + ".bmp");
      const Shot anew = readShot(engine, dir + "/anew" + std::to_string(frame) + ".bmp");
      CHECK(!kept.pixels.empty() && kept.pixels.size() == anew.pixels.size());
      size_t different = 0;
      for (size_t i = 0; i < std::min(kept.pixels.size(), anew.pixels.size()); ++i)
        different += glm::distance(kept.pixels[i], anew.pixels[i]) > 6.0f ? 1 : 0;
      CHECK(different < 12); // (of 230400: the edge of a shadow falls to one texel or the next)
    }
  });
}

// Walking on, the sun's kept shadows draw a small part of what they do at first
TEST_CASE(light_kept_sun_shadows_draw_little_while_walking) {
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto whole = std::make_shared<int>(0), walking = std::make_shared<int>(0);
  const auto walk = [&engine](int frame) {
    const float x = -10.0f + 0.05f * static_cast<float>(frame);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(x, 2.0f, 0.0f), glm::vec3(x + 10, 1.0f, 2.0f));
  };
  steps.step(0, [&engine, walk]() {
    engine.setWindowSize(640, 360);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.3f)))
        .build();
    for (int i = 0; i < 400; ++i)
      engine.create("Pillar",
                    Desc("models/box/box.obj")
                        .at(-40.0f + 4.0f * static_cast<float>(i % 20), 1, -40.0f + 4.0f * static_cast<float>(i / 20))
                        .size(0.5f, 2, 0.5f));
    walk(0);
  });
  steps.step(3, [&render]() {
    render.resetCaches();
    render.setLazyShadows(true);
  });
  steps.step(1, [&render, whole]() { *whole = render.getShadowTriangles(); });
  steps.step(60, [] {});
  for (int frame = 1; frame <= 60; ++frame)
    steps.step(1, [&render, walk, walking, frame]() {
      *walking += render.getShadowTriangles();
      walk(frame);
    });
  steps.step(0, [whole, walking]() {
    CHECK(*whole > 1000);
    CHECK(*walking > 0);
    CHECK(*walking / 60 < *whole / 4);
  });
}

// The kept maps hold nothing they should not after what else can happen to them: something moving goes away, the sun
// turns and stops, a probe is captured with the same maps
TEST_CASE(light_kept_sun_shadows_after_other_changes) {
  const std::string dir = testing::tempDir("shadow_changes");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto frame = std::make_shared<int>(0);
  const auto move = [&engine, frame]() {
    ++*frame;
    for (const char *name : {"First", "Second"})
      if (GameEntity mover = engine.find(name))
        mover.setPosition(mover.position() + glm::vec3(0.07f, 0.0f, 0.03f));
  };
  // As it is seen, then with everything drawn anew
  const auto compare = [&](const std::string &name) {
    steps.step(0, [&engine, dir, name]() { engine.captureScreenshot(dir + "/" + name + "_kept.bmp"); });
    steps.step(1, [&engine, &render, dir, name]() {
      render.resetCaches();
      engine.captureScreenshot(dir + "/" + name + "_anew.bmp");
    });
    steps.step(1, [&engine, dir, name]() {
      const Shot kept = readShot(engine, dir + "/" + name + "_kept.bmp");
      const Shot anew = readShot(engine, dir + "/" + name + "_anew.bmp");
      if (kept.pixels.empty() || kept.pixels != anew.pixels)
        testing::context().fail("the kept shadows differ: " + name);
    });
  };
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Pillar", Desc("models/box/box.obj").at(0, 1, 0).size(1, 2, 1));
    engine.create("First", Desc("models/box/box.obj").at(-3, 1, 0).size(0.7f));
    engine.create("Second", Desc("models/sphere/sphere.obj").at(2, 1, 2).size(0.7f));
  });
  for (int i = 0; i < 8; ++i)
    steps.step(1, move);
  steps.step(1, [&engine, move]() {
    engine.find("First").destroy();
    move();
  });
  steps.step(1, move);
  compare("one_gone");

  for (int i = 0; i < 4; ++i)
    steps.step(1, move);
  steps.step(1, [&engine]() { engine.find("Second").setCastShadows(false); });
  steps.step(1, [] {});
  compare("casts_none");

  steps.step(1, [&engine]() { engine.find("Second").setCastShadows(true); });
  for (int i = 0; i < 6; ++i)
    steps.step(1, [&engine, move, i]() {
      engine.get<Light>(engine.find("Sun").id()).direction = glm::vec3(-0.6f + 0.1f * i, -1.0f, 0.1f * i);
      move();
    });
  steps.step(1, move);
  compare("sun_turned");

  steps.step(4, [&engine, &render]() {
    GameEntity probe = engine.create("Probe", Desc().at(0, 2, 2));
    engine.getComponentManager().addInPlace<Cubemap>(probe.id()).resolution = 64;
    CHECK(render.captureProbe(engine.getSystemManager(), engine.getComponentManager(), probe.id()).has_value());
  });
  steps.step(1, [] {});
  compare("probe_captured");
}

// A custom shader can take a model's shadow anywhere: it is not cut at the edges of where the model would be
TEST_CASE(light_kept_sun_shadows_of_a_shader_that_moves) {
  const std::string dir = testing::tempDir("shader_shadow");
  const std::string shader = dir + "/aside.glsl";
  std::ofstream(shader) << "void vertex(inout VertexData v) { v.position.x += 5.0; }\n";
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  steps.step(0, [&engine, shader]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 9.0f, 9.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.6f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Aside", Desc("models/box/box.obj").at(-2, 2, 0)).setShader(shader);
  });
  steps.step(20, [&engine, dir]() { engine.captureScreenshot(dir + "/kept.bmp"); });
  steps.step(1, [&engine, &render, dir]() {
    render.resetCaches();
    engine.captureScreenshot(dir + "/anew.bmp");
  });
  steps.step(1, [&engine, dir]() {
    const Shot kept = readShot(engine, dir + "/kept.bmp"), anew = readShot(engine, dir + "/anew.bmp");
    CHECK(!kept.pixels.empty() && kept.pixels == anew.pixels);
    CHECK(brightness(kept.at(glm::vec3(3.0f, 0.0f, 1.3f))) < brightness(kept.at(glm::vec3(-2.0f, 0.0f, 1.3f))) * 0.8f);
  });
}

// What moves near a lamp is drawn over its kept scenery, and leaves nothing behind
TEST_CASE(light_lamp_shadows_follow_what_moves) {
  const std::string dir = testing::tempDir("lamp_mover");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto first = std::make_shared<int>(0);
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 7.0f, 7.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Lamp")
        .withTransform(glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0.0f))
        .withLight(Light::point(glm::vec3(1.0f), 6.0f).withRange(14.0f).withShadows(14.0f))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(20, 1, 20));
    engine.create("Pillar", Desc("models/box/box.obj").at(-3, 1, 0).size(0.6f, 2, 0.6f));
    engine.create("Mover", Desc("models/box/box.obj").at(1, 1, -1).size(0.6f));
  });
  steps.step(4, [&render]() { render.resetCaches(); });
  steps.step(1, [&render, first]() { *first = render.getShadowTriangles(); });
  for (int i = 1; i <= 20; ++i)
    steps.step(1, [&engine, &render, first, i]() {
      if (i > 3)
        CHECK(render.getShadowTriangles() < *first); // the ground and the pillar are not drawn again
      engine.get<Transform>(engine.find("Mover").id()).position = glm::vec3(1.0f + 0.1f * i, 1.0f, -1.0f + 0.1f * i);
    });
  steps.step(1, [&engine, dir]() { engine.captureScreenshot(dir + "/kept.bmp"); });
  steps.step(20, [&engine, &render, dir]() { // it has stopped: it is part of the scenery
    CHECK_EQ(render.getPointShadowUpdates(), 0);
    engine.captureScreenshot(dir + "/stopped.bmp");
  });
  steps.step(1, [&engine, &render, dir]() {
    render.resetCaches();
    engine.captureScreenshot(dir + "/anew.bmp");
  });
  steps.step(1, [&engine, dir]() {
    const Shot anew = readShot(engine, dir + "/anew.bmp");
    CHECK(!anew.pixels.empty());
    CHECK(readShot(engine, dir + "/kept.bmp").pixels == anew.pixels);
    CHECK(readShot(engine, dir + "/stopped.bmp").pixels == anew.pixels);
  });
}

// The sun's shadow maps are drawn again when the view, a caster or the sun changes, and only then; what is seen is the
// same as if they were drawn every frame
TEST_CASE(light_sun_shadows_are_kept_while_nothing_moves) {
  const std::string dir = testing::tempDir("kept_shadows");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>(); // each cascade every frame in the tests
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Pillar", Desc("models/box/box.obj").at(0, 1, 0).size(1, 2, 1));
  });
  const auto position = [&engine](const char *name) -> glm::vec3 & {
    return engine.get<Transform>(engine.find(name).id()).position;
  };
  steps.step(24, [&render]() { CHECK_EQ(render.getSunShadowUpdates(), 0); });
  // While it moves each frame has it where it is
  for (int i = 1; i <= 20; ++i)
    steps.step(1, [&render, position, i]() {
      CHECK(i == 1 || render.getSunShadowUpdates() > 0);
      position("Pillar").x = 0.15f * static_cast<float>(i);
    });
  steps.step(1, [&engine, &render, dir]() {
    CHECK(render.getSunShadowUpdates() > 0);
    engine.captureScreenshot(dir + "/moved.bmp");
  });
  steps.step(24, [&render]() { CHECK_EQ(render.getSunShadowUpdates(), 0); });
  steps.step(1, [&engine, &render, dir]() {
    render.resetCaches();
    engine.captureScreenshot(dir + "/again.bmp");
  });
  steps.step(1, [&engine, &render, dir]() {
    CHECK_EQ(render.getSunShadowUpdates(), EngineConfig::SHADOW_CASCADES);
    const Shot moved = readShot(engine, dir + "/moved.bmp"), again = readShot(engine, dir + "/again.bmp");
    CHECK(!moved.pixels.empty() && moved.pixels.size() == again.pixels.size());
    CHECK(moved.pixels == again.pixels);
    // The shadow is where the pillar went, and no longer where it was
    CHECK(brightness(moved.at(glm::vec3(1.5f, 0.0f, 0.0f))) <
          brightness(moved.at(glm::vec3(-1.5f, 0.0f, 0.0f))) * 0.8f);
    engine.get<Light>(engine.find("Sun").id()).direction = glm::vec3(0.6f, -1.0f, 0.0f);
  });
  steps.step(1, [&engine, &render]() {
    CHECK_EQ(render.getSunShadowUpdates(), EngineConfig::SHADOW_CASCADES);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 9.0f), glm::vec3(0.0f));
  });
  steps.step(1, [&render]() { CHECK(render.getSunShadowUpdates() > 0); });
}

// While the sun turns slowly one cascade at a time is drawn again, a part of it a frame, and they end up where they
// would be if all were drawn each frame; when it turns fast they are
TEST_CASE(light_sun_shadows_follow_a_sun_that_turns) {
  const std::string dir = testing::tempDir("turning_sun");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  const auto turn = [&engine](float angle) {
    engine.get<Light>(engine.find("Sun").id()).direction = glm::vec3(std::sin(angle), -std::cos(angle), 0.0f);
  };
  steps.step(0, [&engine, &render, turn]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Pillar", Desc("models/box/box.obj").at(0, 2, 0).size(1, 4, 1));
    turn(0.5f);
    render.setLazyShadows(true);
  });
  steps.step(24, [&engine, dir]() { engine.captureScreenshot(dir + "/before.bmp"); });
  static constexpr int kFrames = 400;
  static constexpr float kSlow = 0.0002f, kFast = 0.002f;
  auto drawn = std::make_shared<int>(0);
  for (int i = 1; i <= kFrames; ++i)
    steps.step(1, [&render, turn, drawn, i]() {
      if (i > 1) {
        CHECK(render.getSunShadowUpdates() <= 1);
        *drawn += render.getSunShadowUpdates();
      }
      turn(0.5f + kSlow * static_cast<float>(i));
    });
  steps.step(40, [&engine, &render, drawn, dir]() { // it stands still again: so do they
    CHECK(*drawn > 10);
    CHECK_EQ(render.getSunShadowUpdates(), 0);
    engine.captureScreenshot(dir + "/turned.bmp");
  });
  steps.step(1, [&engine, &render, dir]() {
    render.setLazyShadows(false);
    engine.captureScreenshot(dir + "/exact.bmp");
  });
  steps.step(1, [&engine, &render, turn, dir]() {
    const Shot before = readShot(engine, dir + "/before.bmp"), turned = readShot(engine, dir + "/turned.bmp"),
               exact = readShot(engine, dir + "/exact.bmp");
    const auto differ = [&exact](const Shot &shot) {
      int count = 0;
      for (size_t i = 0; i < exact.pixels.size(); ++i)
        count += std::abs(brightness(shot.pixels[i]) - brightness(exact.pixels[i])) > 60.0f ? 1 : 0;
      return count;
    };
    CHECK(!exact.pixels.empty() && before.pixels.size() == exact.pixels.size() &&
          turned.pixels.size() == exact.pixels.size());
    if (turned.pixels.size() == exact.pixels.size() && before.pixels.size() == exact.pixels.size()) {
      CHECK(differ(before) > 50);
      CHECK(differ(turned) * 20 < differ(before));
    }
    render.setLazyShadows(true);
    turn(0.6f);
  });
  for (int i = 1; i <= 12; ++i)
    steps.step(1, [&render, turn, i]() {
      if (i > 3)
        CHECK_EQ(render.getSunShadowUpdates(), EngineConfig::SHADOW_CASCADES);
      turn(0.6f + kFast * static_cast<float>(i));
    });
  steps.step(1, [&render]() { render.setLazyShadows(false); });
}

// What comes, goes, or goes and comes back while a cascade is being drawn for the sun as it is now neither leaves a
// shadow nor loses it, whichever moment of the work it falls in: `first` and the six after it. In four tests, for one
// would take a slow machine too long.
static void changeWhileTheSunTurns(Engine &engine, testing::Steps &steps, int first) {
  const std::string dir = testing::tempDir("turning_sun_changes");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  static constexpr int kPosts = 24, kRounds = 7; // (the work takes a frame for each post, and a few more)
  const auto turn = [&engine](float angle) {
    engine.get<Light>(engine.find("Sun").id()).direction = glm::vec3(std::sin(angle), -std::cos(angle), 0.0f);
  };
  steps.step(0, [&engine, &render, turn]() {
    engine.setWindowSize(640, 360);
    // Near enough for the ground looked at to be in the first cascade, the one whose work the rounds go through
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 4.5f, 4.5f), glm::vec3(0, 0, 1));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    for (int i = 0; i < kPosts; ++i)
      engine.create("Post",
                    Desc("models/box/box.obj").at(-6.0f + static_cast<float>(i) * 0.5f, 0.5f, -4).size(0.2f, 1, 0.2f));
    engine.create("Pillar", Desc("models/box/box.obj").at(-3, 1, 1).size(0.6f, 2, 0.6f));
    turn(0.5f);
    render.setLazyShadows(true);
    render.setSunTurnTriangles(1); // a model a frame
  });
  steps.step(24, []() {});
  for (int round = first; round < first + kRounds; ++round) {
    const std::string shot = dir + "/" + std::to_string(round) + ".bmp";
    // Far enough for every cascade to be drawn again, so that each round finds them as the one before did
    steps.step(1, [turn, round, first]() { turn(0.5f + 0.01f * static_cast<float>(round - first + 1)); });
    steps.step(round + 1, [&engine]() {
      engine.create("Guest", Desc("models/box/box.obj").at(2, 1, 1).size(0.6f, 2, 0.6f));
      engine.get<Transform>(engine.find("Pillar").id()).position.y = 30.0f;
    });
    steps.step(1, [&engine]() {
      engine.find("Guest").destroy();
      engine.get<Transform>(engine.find("Pillar").id()).position.y = 1.0f;
    });
    steps.step(100, [&engine, shot]() { engine.captureScreenshot(shot); });
    steps.step(1, [&engine, shot]() {
      const Shot kept = readShot(engine, shot);
      const float lit = brightness(kept.at({0.5f, 0.0f, 1.0f}));
      CHECK(lit > 0.0f);
      CHECK_NEAR(brightness(kept.at({2.7f, 0.0f, 1.0f})), lit, lit * 0.1f); // where the guest's shadow was
      CHECK(brightness(kept.at({-2.3f, 0.0f, 1.0f})) < lit * 0.8f);         // where the pillar's is
    });
  }
  steps.step(1, [&render]() { render.setLazyShadows(false); });
}

TEST_CASE(light_sun_shadows_of_what_changes_while_the_sun_turns_1) { changeWhileTheSunTurns(engine, steps, 0); }
TEST_CASE(light_sun_shadows_of_what_changes_while_the_sun_turns_2) { changeWhileTheSunTurns(engine, steps, 7); }
TEST_CASE(light_sun_shadows_of_what_changes_while_the_sun_turns_3) { changeWhileTheSunTurns(engine, steps, 14); }
TEST_CASE(light_sun_shadows_of_what_changes_while_the_sun_turns_4) { changeWhileTheSunTurns(engine, steps, 21); }

// While the camera zooms the kept shadows go on being used, a little coarser, and once it stops they are as if drawn
// anew
TEST_CASE(light_sun_shadows_are_kept_while_the_camera_zooms) {
  const std::string dir = testing::tempDir("zoomed_sun");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto whole = std::make_shared<int>(0);
  static constexpr int kFrames = 60;
  const auto zoom = [&engine](float fov) { engine.get<Camera>(engine.find("TestCamera").id()).fov = fov; };
  // In to a third, and out again
  const auto fovAt = [](int frame) {
    return 40.0f + 20.0f * std::cos(static_cast<float>(frame) * 6.2831853f / kFrames);
  };
  steps.step(0, [&engine, &render, zoom]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    for (int i = 0; i < 9; ++i)
      engine.create("Post", Desc("models/box/box.obj").at(-8.0f + 2.0f * i, 1, 0).size(0.5f, 2, 0.5f));
    zoom(60.0f);
    render.setLazyShadows(true);
  });
  steps.step(24, []() {});
  for (int i = 1; i <= kFrames; ++i) {
    const std::string shot = dir + "/" + std::to_string(i) + ".bmp";
    steps.step(1, [&engine, zoom, fovAt, i, shot]() {
      zoom(fovAt(i));
      engine.captureScreenshot(shot);
    });
    steps.step(1, [&engine, &render, whole, shot]() {
      *whole += render.getSunShadowUpdates();
      const Shot seen = readShot(engine, shot);
      const float lit = brightness(seen.at({-1.0f, 0.0f, 1.5f}));
      CHECK(lit > 0.0f);
      CHECK_NEAR(brightness(seen.at({1.0f, 0.0f, 1.5f})), lit, lit * 0.1f);
      CHECK(brightness(seen.at({0.8f, 0.0f, 0.0f})) < lit * 0.8f); // a post's shadow
    });
  }
  steps.step(0, [whole]() { CHECK(*whole < kFrames * EngineConfig::SHADOW_CASCADES / 2); });
  for (const float fov : {24.0f, 60.0f}) {
    const std::string name = dir + "/" + std::to_string(static_cast<int>(fov));
    steps.step(1, [zoom, fov]() { zoom(fov); });
    steps.step(60, [&engine, &render, name]() {
      CHECK_EQ(render.getSunShadowUpdates(), 0);
      engine.captureScreenshot(name + "kept.bmp");
    });
    steps.step(1, [&engine, &render, name]() {
      render.setLazyShadows(false);
      render.resetCaches();
      engine.captureScreenshot(name + "anew.bmp");
    });
    steps.step(1, [&engine, &render, name]() {
      render.setLazyShadows(true);
      const Shot kept = readShot(engine, name + "kept.bmp"), anew = readShot(engine, name + "anew.bmp");
      CHECK(!kept.pixels.empty() && kept.pixels == anew.pixels);
    });
    steps.step(20, []() {});
  }
}

namespace {
// A camera with a scope over a field of posts, and pictures of it
struct ScopeScene {
  Engine &engine;
  std::string dir;
  RenderSystem &render = engine.getSystemManager().getSystem<RenderSystem>();
  int triangles = 0; // of the shadows, in the frame the view opened again

  ScopeScene(Engine &engine, const char *name) : engine(engine), dir(testing::tempDir(name)) {}

  void make() {
    engine.setWindowSize(640, 360);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.6f, -1.0f, 0.2f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(120, 1, 120));
    for (int i = 0; i < 40; ++i) {
      const float angle = 0.7f * static_cast<float>(i), far = 6.0f + 0.5f * static_cast<float>(i);
      engine.create(
          "Post", Desc("models/box/box.obj").at(far * std::sin(angle), 1, -far * std::cos(angle)).size(0.5f, 2, 0.5f));
    }
    look(80.0f, 0.0f);
    render.setLazyShadows(true);
    render.setSunTurnTriangles(100);
  }
  void look(float fov, float angle) {
    Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
    camera.fov = fov;
    camera.lookAt(glm::vec3(0, 5, 0), glm::vec3(10.0f * std::sin(angle), 0, -10.0f * std::cos(angle)));
  }
  void turnSun(float by) { engine.get<Light>(engine.find("Sun").id()).direction = glm::vec3(0.6f + by, -1.0f, 0.2f); }
  void shoot(const std::string &name) { engine.captureScreenshot(dir + "/" + name + ".bmp"); }
  void exact(const std::string &name) {
    render.setLazyShadows(false);
    render.resetCaches();
    shoot(name);
  }
  // The share of the pixels of two pictures that are plainly not the same
  float apart(const std::string &a, const std::string &b) {
    const Shot one = readShot(engine, dir + "/" + a + ".bmp"), other = readShot(engine, dir + "/" + b + ".bmp");
    CHECK(!one.pixels.empty() && one.pixels.size() == other.pixels.size());
    size_t differ = 0;
    for (size_t i = 0; i < std::min(one.pixels.size(), other.pixels.size()); ++i)
      differ += std::abs(brightness(one.pixels[i]) - brightness(other.pixels[i])) > 60.0f ? 1 : 0;
    return static_cast<float>(differ) / static_cast<float>(std::max(one.pixels.size(), size_t(1)));
  }
};

} // namespace

// A scope: the field of view jumps in one frame. Going in, the shadows there are serve until finer ones are made;
// coming back, those of the wide view are ready, wherever the camera turned meanwhile, with a sun that turns slowly and
// something that moves too.
TEST_CASE(light_sun_shadows_are_ready_when_the_camera_zooms_at_once) {
  static constexpr int kIn = 160;
  const auto scene = std::make_shared<ScopeScene>(engine, "scoped_sun");
  steps.step(0, [scene]() { scene->make(); });
  steps.step(30, []() {});
  for (int round = 0; round < 3; ++round) { // still; with a sun that turns; with something that moves
    const std::string name = std::to_string(round);
    const float turned = 1.5f * static_cast<float>(round + 1);
    const auto live = [&engine, scene, round](int frame) {
      if (round == 1)
        scene->turnSun(0.00005f * static_cast<float>(frame));
      if (round == 2)
        engine.find("Post").setPosition({0.02f * static_cast<float>(frame % 40), 1, -6});
    };
    for (int i = 0; i < kIn; ++i)
      steps.step(1, [scene, live, name, turned, i]() {
        live(i);
        scene->look(20.0f, turned * std::min(static_cast<float>(i) / 40.0f, 1.0f)); // in, and it turns
        if (i == 1)
          CHECK(scene->render.getSunShadowUpdates() < 3); // nothing is drawn whole for it
        if (i == kIn - 1)
          scene->shoot("scoped" + name);
      });
    steps.step(1, [scene, live, name, turned]() {
      live(kIn);
      scene->look(80.0f, turned);
      scene->shoot("back" + name);
    });
    steps.step(1, [scene, live, name]() {
      scene->triangles = scene->render.getShadowTriangles();
      live(kIn);
      scene->exact("backExact" + name);
    });
    steps.step(1, [scene, live, name, turned]() {
      CHECK(scene->triangles * 2 < scene->render.getShadowTriangles()); // little of it had to be drawn for that
      live(kIn - 1);
      scene->look(20.0f, turned);
      scene->exact("scopedExact" + name);
    });
    steps.step(1, [scene, name]() {
      CHECK(scene->apart("back" + name, "backExact" + name) < 0.004f);
      CHECK(scene->apart("scoped" + name, "scopedExact" + name) < 0.004f);
      scene->look(80.0f, 0.0f);
      scene->render.setLazyShadows(true);
    });
    steps.step(30, []() {});
  }
}

// Out again however soon: before the finer maps are made, between them and after; by way of another zoom; while the sun
// turns and the work never ends, with the camera turning too
TEST_CASE(light_sun_shadows_are_ready_after_a_quick_scope) {
  struct Scope {
    int frames;
    bool twice, busy;
  };
  const auto scene = std::make_shared<ScopeScene>(engine, "quick_scope");
  steps.step(0, [scene]() { scene->make(); });
  for (const Scope &scope : {Scope{1, false, false}, Scope{3, false, false}, Scope{10, false, false},
                             Scope{45, false, false}, Scope{90, true, false}, Scope{150, false, true}}) {
    const std::string name = std::to_string(scope.frames);
    const float turned = scope.busy ? 1.2f : 0.0f;
    const auto sun = [scene, scope](int frame) {
      if (scope.busy)
        scene->turnSun(0.0001f * static_cast<float>(frame));
    };
    steps.step(1, [scene]() {
      scene->render.setLazyShadows(true);
      scene->look(80.0f, 0.0f);
    });
    steps.step(60, [scene, scope]() { scene->render.setSunTurnTriangles(scope.busy ? 1 : 100); });
    for (int i = 0; i < scope.frames; ++i)
      steps.step(1, [scene, sun, scope, turned, i]() {
        sun(i);
        scene->look(scope.twice && i < 40 ? 45.0f : 15.0f, turned * std::min(static_cast<float>(i) / 60.0f, 1.0f));
      });
    steps.step(1, [scene, sun, name, scope, turned]() {
      sun(scope.frames);
      scene->look(80.0f, turned);
      scene->shoot(name);
    });
    steps.step(1, [scene, name]() {
      scene->triangles = scene->render.getShadowTriangles();
      scene->exact(name + "Exact");
    });
    steps.step(1, [scene, name]() {
      CHECK(scene->triangles * 8 < scene->render.getShadowTriangles()); // next to nothing had to be drawn for it
      CHECK(scene->apart(name, name + "Exact") < 0.004f);
    });
  }
}

// The maps have depth for so far along the light around the camera. One that goes far that way, as in a long fall, has
// them made again little by little on the way, not all at once where it ends.
namespace {
// `turn`: of the sun, in degrees a frame
void checkLongFall(Engine &engine, testing::Steps &steps, float turn) {
  static constexpr int kFrames = 400;
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  const auto most = std::make_shared<int>(0), all = std::make_shared<int>(0);
  const auto at = [&engine](int frame) {
    const float y = 5.0f - 2.0f * static_cast<float>(frame);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, y, 0), glm::vec3(0, y - 2.0f, -10));
  };
  steps.step(0, [&engine, &render, at]() {
    engine.setWindowSize(640, 360);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f)))
        .build();
    engine.create("Shaft", Desc("models/box/box.obj").at(0, -400, -12).size(4, 900, 1));
    at(0);
    render.setLazyShadows(true);
  });
  steps.step(30, []() {});
  for (int i = 1; i <= kFrames; ++i)
    steps.step(1, [&engine, &render, at, most, all, i, turn]() {
      if (i > 1) {
        *most = std::max(*most, render.getSunShadowUpdates());
        *all += render.getSunShadowUpdates();
      }
      at(i);
      engine.find("Sun").setRotation({0.0f, 0.0f, turn * static_cast<float>(i)});
    });
  steps.step(0, [most, all]() {
    CHECK(*all > 0);
    CHECK(*most <= 1);
  });
}
} // namespace

TEST_CASE(light_sun_shadows_follow_a_long_fall) { checkLongFall(engine, steps, 0.0f); }
TEST_CASE(light_sun_shadows_follow_a_long_fall_while_the_sun_turns) { checkLongFall(engine, steps, 0.005f); }

// What stands farther toward the sun than the maps have depth for casts its shadow all the same
TEST_CASE(light_sun_shadows_of_what_is_far_toward_the_sun) {
  const std::string dir = testing::tempDir("light_far_caster");
  const glm::vec3 light = glm::normalize(glm::vec3(1.0f, -0.4f, 0.0f));
  steps.step(0, [&engine, light]() {
    makeFloor(engine);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(light))
        .build();
    aimCamera(engine, {0, 6, 8}, {0, 0, 0});
  });
  steps.step(10, [&engine, dir]() { engine.captureScreenshot(dir + "/lit.bmp", 0.0f, false); });
  steps.step(2, [&engine, light]() {
    const glm::vec3 far = light * -900.0f;
    engine.create("Peak", Desc("models/box/box.obj").at(far.x, far.y, far.z).size(20, 20, 20));
  });
  steps.step(10, [&engine, dir]() { engine.captureScreenshot(dir + "/shaded.bmp", 0.0f, false); });
  steps.step(2, [dir]() {
    if (!gpu::limits().depthClamp)
      return; // such a GPU has as much depth as it has
    const float lit = readPicture(dir + "/lit.bmp").brightness(0.5f, 0.5f);
    CHECK(lit > 20.0f);
    CHECK(readPicture(dir + "/shaded.bmp").brightness(0.5f, 0.5f) < lit * 0.8f);
  });
}

// The maps that only some scenes need, for what moves, go with the scene that needed them
TEST_CASE(light_shadow_maps_for_what_moves_go_with_the_scene) {
  const Renderer &renderer = engine.getSystemManager().getSystem<RenderSystem>().getRenderer();
  steps.step(0, [&engine]() {
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.3f, -1.0f, 0.0f)))
        .build();
    engine.create("Mover", Desc("models/box/box.obj").at(0, 1, 0));
  });
  for (int i = 0; i < 4; ++i)
    steps.step(2, [&engine, i]() { engine.find("Mover").setPosition({0.1f * static_cast<float>(i), 1, 0}); });
  steps.step(1, [&engine, &renderer]() {
    CHECK(static_cast<bool>(renderer.movingSunShadows()));
    engine.loadScene("../tests/fixtures/loading_scene.json");
  });
  steps.step(8, [&engine, &renderer]() {
    CHECK(engine.find("Mover").id() == -1);
    CHECK(static_cast<bool>(renderer.sunShadows()));
    CHECK(!renderer.movingSunShadows());
  });
}

// The kept shadows are told apart by what casts them and where, together: two different things that change places are
// the same things at the same places, but not the same shadow
TEST_CASE(light_sun_shadows_follow_models_that_change_places) {
  const std::string dir = testing::tempDir("swapped_shadows");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Box", Desc("models/box/box.obj").at(-2, 1, 0));
    engine.create("Ball", Desc("models/sphere/sphere.obj").at(2, 1, 0));
  });
  steps.step(24, [&engine, &render]() {
    CHECK_EQ(render.getSunShadowUpdates(), 0);
    std::swap(engine.get<Transform>(engine.find("Box").id()).position,
              engine.get<Transform>(engine.find("Ball").id()).position);
  });
  steps.step(1, [&engine, &render, dir]() {
    CHECK(render.getSunShadowUpdates() > 0);
    engine.captureScreenshot(dir + "/swapped.bmp");
  });
  steps.step(1, [&engine, &render, dir]() {
    render.resetCaches();
    engine.captureScreenshot(dir + "/again.bmp");
  });
  steps.step(1, [&engine, dir]() {
    const Shot swapped = readShot(engine, dir + "/swapped.bmp"), again = readShot(engine, dir + "/again.bmp");
    CHECK(!swapped.pixels.empty() && swapped.pixels == again.pixels);
  });
}

// A cascade draws only what casts into the part of it the camera sees: nothing that does may be left out
TEST_CASE(light_sun_shadow_casters_into_the_view_are_kept) {
  std::mt19937 random(11);
  std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
  const auto somewhere = [&](float reach) { return glm::vec3(unit(random), unit(random), unit(random)) * reach; };
  int into = 0, lost = 0, away = 0, dropped = 0;
  for (int view = 0; view < 60; ++view) {
    // A slice of what a camera sees, and the light: straight down, level or along the view too
    const glm::vec3 eye = somewhere(20.0f), forward = glm::normalize(somewhere(1.0f) + glm::vec3(0, 0, 1e-3f));
    const glm::vec3 side = glm::normalize(glm::cross(forward, glm::vec3(0.1f, 1.0f, 0.2f)));
    const glm::vec3 up = glm::cross(side, forward);
    const glm::vec3 light = view % 6 == 0   ? glm::vec3(0, -1, 0)
                            : view % 6 == 1 ? forward
                            : view % 6 == 2 ? side
                                            : glm::normalize(somewhere(1.0f) + glm::vec3(1e-3f));
    glm::vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
      const float depth = (i & 4) ? 30.0f : 4.0f;
      corners[i] =
          eye + forward * depth + side * ((i & 1 ? 0.9f : -0.9f) * depth) + up * ((i & 2 ? 0.5f : -0.5f) * depth);
    }
    Frustum casting(glm::mat4(1e-4f)); // (planes far away: only the added ones are tested)
    for (glm::vec4 &plane : casting.planes)
      plane = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    casting.keepCastersInto(corners, light, 0.01f);
    CHECK(casting.count > 6 && casting.count <= 15);
    for (int sample = 0; sample < 400; ++sample) {
      const float a = unit(random) * 0.5f + 0.5f, b = unit(random) * 0.5f + 0.5f, c = unit(random) * 0.5f + 0.5f;
      const glm::vec3 seen =
          glm::mix(glm::mix(glm::mix(corners[0], corners[1], a), glm::mix(corners[2], corners[3], a), b),
                   glm::mix(glm::mix(corners[4], corners[5], a), glm::mix(corners[6], corners[7], a), b), c);
      // Between the light and a place in view, off the line by less than its radius
      const float radius = 1.0f + unit(random) * 0.9f;
      const glm::vec3 caster = seen - light * (unit(random) * 0.5f + 0.5f) * 80.0f + somewhere(radius * 0.57f);
      ++into;
      lost += !casting.intersectsSphere(caster, radius);
      // Past all of it: its shadow falls where the camera does not see
      ++away;
      dropped += !casting.intersectsSphere(seen + light * 90.0f, radius);
    }
  }
  CHECK(into > 0);
  CHECK_EQ(lost, 0);
  CHECK_EQ(dropped, away);
}

// One directional light casts the sun shadow: the first with castShadows (on for a new sun); it goes first to the
// shaders. With none on, or the one on put out, there is no sun shadow.
TEST_CASE(light_shadow_sun_is_the_first_with_cast_shadows) {
  const auto suns = std::make_shared<std::vector<Entity>>();
  steps.step(0, [&engine, suns]() {
    suns->push_back(
        engine.entities().create("SunA").withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f))).build());
    suns->push_back(
        engine.entities().create("SunB").withLight(Light::directional(glm::vec3(1.0f, 0.0f, 0.0f))).build());
  });
  steps.step(2, [&engine, suns]() {
    CHECK(engine.get<Light>((*suns)[0]).castShadows); // Light::directional casts it
    CHECK_EQ(lightsOf(engine).shadowSun(engine.getComponentManager(), &engine.getEntityManager()), (*suns)[0]);
    engine.get<Light>((*suns)[0]).castShadows = false;
  });
  steps.step(2, [&engine, suns]() {
    CHECK_EQ(lightsOf(engine).shadowSun(engine.getComponentManager(), &engine.getEntityManager()), (*suns)[1]);
    const auto &directional = lightsOf(engine).directionalLights();
    CHECK_EQ(int(directional.size()), 2);
    if (!directional.empty())
      CHECK(testing::isNear(directionOf(directional[0]), glm::vec3(1.0f, 0.0f, 0.0f), 1e-5f)); // SunB first
    engine.get<Light>((*suns)[1]).dimmer = 0.0f; // put out: no sun casts the shadow now
  });
  steps.step(2, [&engine, suns]() {
    CHECK_EQ(lightsOf(engine).shadowSun(engine.getComponentManager(), &engine.getEntityManager()), Entity(-1));
    const auto &directional = lightsOf(engine).directionalLights();
    CHECK_EQ(int(directional.size()), 1); // SunA still lights, without a shadow
    if (!directional.empty())
      CHECK(testing::isNear(directionOf(directional[0]), glm::vec3(0.0f, -1.0f, 0.0f), 1e-5f));
  });
}

// A sun without castShadows lights and casts no shadow
TEST_CASE(light_sun_without_cast_shadows_casts_none) {
  const std::string dir = testing::tempDir("light_sun_no_shadow");
  steps.step(0, [&engine]() {
    makeFloor(engine);
    engine.create("Pillar", Desc("box").at(0, 2.0f, 0).size(1, 4, 3).color(0.8f, 0.8f, 0.8f));
    Light sun = Light::directional(glm::vec3(0.0f, -1.0f, 0.0f));
    sun.castShadows = false;
    engine.entities().create("Sun").withTransform(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 45.0f)).withLight(sun).build();
    aimCamera(engine, glm::vec3(0.0f, 40.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  });
  steps.step(4, [&engine, dir]() { engine.captureScreenshot(dir + "/sun.bmp", 0.0f, false); });
  steps.step(2, [&engine, dir]() {
    const Shot shot = readShot(engine, dir + "/sun.bmp");
    CHECK(!shot.pixels.empty());
    if (shot.pixels.empty())
      return;
    const float lit = brightness(shot.at(glm::vec3(-4.0f, 0.0f, 0.0f)));
    CHECK(lit > 100.0f);
    CHECK(brightness(shot.at(glm::vec3(2.5f, 0.0f, 0.0f))) > lit * 0.9f); // where the shadow would fall: lit
  });
}

// Two suns from opposite sides, the second one casting the shadow: only its shadow shows, and the first one still
// lights where that shadow falls (before, every directional light took the first one's shadow)
TEST_CASE(light_only_the_shadow_sun_casts_a_shadow) {
  const std::string dir = testing::tempDir("light_two_suns");
  steps.step(0, [&engine]() {
    makeFloor(engine);
    engine.create("Pillar", Desc("box").at(0, 2.0f, 0).size(1, 4, 3).color(0.8f, 0.8f, 0.8f));
    // SunA travels to +X (its shadow would fall to +X), SunB to -X and casts the shadow (to -X)
    const Entity a = engine.entities()
                         .create("SunA")
                         .withTransform(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 45.0f))
                         .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f), 0.5f))
                         .build();
    engine.get<Light>(a).castShadows = false;
    const Entity b = engine.entities()
                         .create("SunB")
                         .withTransform(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -45.0f))
                         .withLight(Light::directional(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f), 0.5f))
                         .build();
    engine.get<Light>(b).castShadows = true;
    aimCamera(engine, glm::vec3(0.0f, 40.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.0f));
  });
  steps.step(4, [&engine, dir]() { engine.captureScreenshot(dir + "/suns.bmp", 0.0f, false); });
  steps.step(2, [&engine, dir]() {
    const Shot shot = readShot(engine, dir + "/suns.bmp");
    CHECK(!shot.pixels.empty());
    if (shot.pixels.empty())
      return;
    const float both = brightness(shot.at(glm::vec3(0.0f, 0.0f, 5.0f)));    // beside the pillar: both suns
    const float notA = brightness(shot.at(glm::vec3(2.5f, 0.0f, 0.0f)));    // where SunA's shadow would be
    const float underB = brightness(shot.at(glm::vec3(-2.5f, 0.0f, 0.0f))); // in SunB's shadow: SunA alone
    CHECK(both > 60.0f);
    CHECK(notA > both * 0.85f);
    CHECK(underB < both * 0.8f);
    CHECK(underB > both * 0.2f);
  });
}

// The shadowed sun is first even past the cap on directional lights: the fifth sun, casting shadows, is index 0
TEST_CASE(light_shadow_sun_is_kept_past_the_directional_cap) {
  const auto last = std::make_shared<Entity>(-1);
  steps.step(0, [&engine, last]() {
    for (int i = 0; i < EngineConfig::MAX_DIRECTIONAL_LIGHTS; ++i) {
      Light plain = Light::directional(glm::vec3(0.0f, -1.0f, 0.0f));
      plain.castShadows = false;
      engine.entities().create("Sun" + std::to_string(i)).withLight(plain).build();
    }
    Light shadowed = Light::directional(glm::vec3(1.0f, 0.0f, 0.0f));
    shadowed.castShadows = true;
    *last = engine.entities().create("Shadowed").withLight(shadowed).build();
  });
  steps.step(2, [&engine, last]() {
    CHECK_EQ(lightsOf(engine).shadowSun(engine.getComponentManager(), &engine.getEntityManager()), *last);
    const auto &directional = lightsOf(engine).directionalLights();
    CHECK_EQ(int(directional.size()), EngineConfig::MAX_DIRECTIONAL_LIGHTS);
    if (!directional.empty())
      CHECK(testing::isNear(directionOf(directional[0]), glm::vec3(1.0f, 0.0f, 0.0f), 1e-5f));
  });
}

// Scene format 4: an older file's first sun keeps the sun shadow and the others lose it (they wrote false, which did
// nothing); a file of format 4 keeps what it says; a sun without the key casts it
TEST_CASE(light_old_scene_files_keep_their_sun_shadow) {
  const std::string dir = testing::tempDir("light_sun_format");
  const auto write = [&dir](const char *name, const std::string &text) {
    std::ofstream(dir + "/" + name) << text;
    return dir + "/" + name;
  };
  const std::string sun = R"({"type":"directional","direction":[0,-1,0],"castShadows":false})";
  const std::string old = write("old.json", R"({"format":"keep-scene","version":3,"entities":[
    {"name":"Lamp","components":{"Transform":{},"Light":{"type":"point","castShadows":false}}},
    {"name":"Dark","components":{"Transform":{},"Light":{"type":"directional","intensity":0,"castShadows":false}}},
    {"name":"First","components":{"Transform":{},"Light":)" +
                                                sun + R"(}},
    {"name":"Second","components":{"Transform":{},"Light":)" +
                                                sun + R"(}}]})");
  const std::string current = write("current.json", R"({"format":"keep-scene","version":4,"entities":[
    {"name":"Off","components":{"Transform":{},"Light":)" +
                                                        sun + R"(}},
    {"name":"NoKey","components":{"Transform":{},"Light":{"type":"directional"}}}]})");
  engine.loadScene(old);
  waitForScene(steps, engine);
  steps.step(1, [&engine, current]() {
    CHECK(engine.get<Light>(entityNamed(engine, "First")).castShadows);
    CHECK(!engine.get<Light>(entityNamed(engine, "Second")).castShadows);
    CHECK(!engine.get<Light>(entityNamed(engine, "Lamp")).castShadows); // only suns change
    CHECK(!engine.get<Light>(entityNamed(engine, "Dark")).castShadows); // put out, it did not cast it
    engine.loadScene(current);
  });
  waitForScene(steps, engine);
  steps.step(1, [&engine]() {
    CHECK(!engine.get<Light>(entityNamed(engine, "Off")).castShadows);
    CHECK(engine.get<Light>(entityNamed(engine, "NoKey")).castShadows);
    CHECK_EQ(lightsOf(engine).shadowSun(engine.getComponentManager(), &engine.getEntityManager()),
             entityNamed(engine, "NoKey"));
  });
}

// Another quality of the shadows has maps of another size, drawn at once, the sun's and the lamps'
TEST_CASE(light_shadow_quality) {
  const std::string dir = testing::tempDir("shadow_quality");
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    Light lamp;
    lamp.castShadows = true;
    engine.entities()
        .create("Lamp")
        .withTransform(glm::vec3(0.0f, 4.0f, 3.0f), glm::vec3(0.0f))
        .withLight(lamp)
        .build();
    engine.create("Ground", Desc("models/box/box.obj").at(0, -0.5f, 0).size(40, 1, 40));
    engine.create("Pillar", Desc("models/box/box.obj").at(0, 1, 0).size(1, 2, 1));
  });
  steps.step(24, [] {});
  for (const ShadowQuality quality : {ShadowQuality::Low, ShadowQuality::High, ShadowQuality::Medium}) {
    steps.step(1, [&engine, &render, quality, dir]() {
      CHECK_EQ(render.getSunShadowUpdates(), 0); // nothing moves
      engine.graphics().setShadowQuality(quality);
      engine.captureScreenshot(dir + "/seen.bmp");
    });
    steps.step(1, [&engine, &render, quality, dir]() {
      CHECK_EQ(render.getSunShadowUpdates(), EngineConfig::SHADOW_CASCADES);
      CHECK_EQ(render.getPointShadowUpdates(), 1);
      CHECK_EQ(gpu::descOf(render.getRenderer().sunShadows()).width, sunShadowMapSize(quality));
      CHECK_EQ(gpu::descOf(render.getRenderer().pointShadows()).width, lampShadowSize(quality));
      const Shot shot = readShot(engine, dir + "/seen.bmp");
      CHECK(brightness(shot.at(glm::vec3(-1.2f, 0.0f, 0.0f))) <
            brightness(shot.at(glm::vec3(1.2f, 0.0f, 0.0f))) * 0.9f);
    });
    steps.step(24, [] {});
  }
}

// A lamp's shadows are as detailed as its map can show, and not drawn again for a change of detail alone more than one
// face of a lamp a frame
TEST_CASE(light_lamp_shadows_wait_their_turn_for_a_new_level) {
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  auto updates = std::make_shared<std::vector<int>>();
  static constexpr int kLamps = 4;
  const auto look = [&engine](float far) {
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 2.0f, far), glm::vec3(0.0f));
  };
  steps.step(0, [&engine, look]() {
    engine.setWindowSize(640, 360);
    look(5.0f);
    for (int i = 0; i < kLamps; ++i) {
      const float x = -4.5f + 3.0f * i;
      engine.entities()
          .create("Lamp")
          .withTransform(glm::vec3(x, 0.9f, 0.0f), glm::vec3(0.0f))
          .withLight(Light::point(glm::vec3(1.0f), 1.0f).withRange(1.4f).withShadows(1.4f))
          .build();
      engine.create("Ball", Desc("models/sphere/sphere.obj").at(x, 0, 0).size(0.5f));
    }
  });
  steps.step(20, [&render, look]() {
    CHECK_EQ(render.getPointShadowCount(), kLamps);
    CHECK_EQ(render.getPointShadowUpdates(), 0); // nothing moves
    render.setLazyShadows(true);
    look(90.0f);
  });
  for (int i = 0; i < kLamps * 6 + 3; ++i)
    steps.step(1, [&render, updates]() { updates->push_back(render.getPointShadowUpdates()); });
  steps.step(0, [updates]() {
    int all = 0;
    for (int each : *updates) {
      CHECK(each <= 1);
      all += each;
    }
    CHECK(all >= kLamps && all <= kLamps * 6); // each face it is seen in had its turn
    CHECK_EQ(updates->back(), 0);
  });
  // What moves does not wait
  steps.step(0, [&engine]() {
    for (GameEntity &ball : engine.findAll("Ball"))
      ball.setPosition(ball.position() + glm::vec3(0.0f, 0.05f, 0.0f));
  });
  steps.step(1, [&render]() { CHECK_EQ(render.getPointShadowUpdates(), kLamps); });
}

TEST_CASE(light_models_that_cast_no_shadow) {
  const std::string file = testing::tempDir("no_caster") + "/scene.json";
  auto &render = engine.getSystemManager().getSystem<RenderSystem>();
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 8.0f), glm::vec3(0.0f));
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(-0.6f, -1.0f, 0.0f)))
        .build();
    GameEntity crate = engine.create("Crate", Desc("models/box/box.obj").at(0, 1, 0));
    CHECK(crate.castsShadows());
  });
  steps.step(1, [&render]() { render.resetCaches(); }); // nothing moves: they would not be drawn again
  steps.step(1, [&engine, &render]() {
    CHECK(render.getShadowTriangles() > 0);
    engine.find("Crate").setCastShadows(false);
    CHECK(!engine.find("Crate").castsShadows());
  });
  steps.step(1, [&render]() { render.resetCaches(); });
  steps.step(1, [&engine, &render, file]() {
    CHECK_EQ(render.getShadowTriangles(), 0);
    engine.create("Other", Desc("models/box/box.obj").at(3, 1, 0));
    CHECK(testing::saveWholeScene(engine, file));
    engine.loadScene(file);
  });
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine]() {
    CHECK(!engine.find("Crate").castsShadows());
    CHECK(engine.find("Other").castsShadows());
  });
}
