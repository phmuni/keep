// Wet places (WetArea): what is in one is darker and shines, and dries toward its edge
#include "components/hidden.h"
#include "components/model.h"
#include "components/wetArea.h"
#include "describe.h"
#include "engine/engine.h"
#include "gpu/gpu.h"
#include "picture.h"
#include "rendering/resources/material.h"
#include "rendering/wetAreas.h"
#include "systems/render/resourceSystem.h"
#include "testing.h"
#include <cmath>
#include <limits>

TEST_CASE(wet_area_darkens_what_is_inside) {
  const std::string dir = testing::tempDir("wet_area");
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.setToggle(Toggle::Bloom, false);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 8.0f, 0.1f), glm::vec3(0.0f));
    engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(20, 1, 20).color(0.8f, 0.6f, 0.4f)).setRoughness(1.0f);
  });
  const auto shot = [&](const std::string &name) {
    steps.step(3, [&engine, dir, name]() { engine.captureScreenshot(dir + "/" + name + ".bmp"); });
  };
  shot("dry");
  steps.step(3, [&engine]() {
    WetArea area;
    area.size = glm::vec3(4.0f, 1.0f, 4.0f);
    engine.create("Wet", Desc()).setWetArea(area);
    CHECK(engine.find("Wet").has("WetArea"));
  });
  shot("wet");
  steps.step(3, [&engine]() { engine.find("Wet").setPosition(glm::vec3(0.0f, 3.0f, 0.0f)); }); // over the floor
  shot("above");
  steps.step(3, [&engine]() {
    engine.find("Wet").setPosition(glm::vec3(0.0f));
    engine.get<WetArea>(engine.find("Wet").id()).enabled = false;
  });
  shot("off");
  steps.step(3, [&engine]() { engine.find("Wet").removeWetArea(); });
  shot("removed");
  steps.step(1, [dir]() {
    const Picture dry = readPicture(dir + "/dry.bmp"), wet = readPicture(dir + "/wet.bmp");
    const glm::vec2 middle(0.5f, 0.5f), corner(0.1f, 0.1f);
    CHECK(wet.at(middle.x, middle.y).g < dry.at(middle.x, middle.y).g * 0.85f);
    CHECK_NEAR(wet.at(corner.x, corner.y), dry.at(corner.x, corner.y), 1.0f);
    for (const char *name : {"above", "off", "removed"}) {
      const Picture same = readPicture(dir + "/" + name + ".bmp");
      CHECK_NEAR(same.at(middle.x, middle.y), dry.at(middle.x, middle.y), 1.0f);
    }
  });
}

// What the shaders are given: nothing without one that shows, whatever its values
TEST_CASE(wet_areas_that_say_nothing_are_left_out) {
  steps.step(0, [&engine]() {
    WetAreas areas;
    auto &components = engine.getComponentManager();
    GameEntity wet = engine.create("Wet", Desc().at(10, 0, -30));
    wet.setWetArea({});
    const auto squareOf = [&](const glm::vec3 &eye) {
      areas.gather(components);
      shaders::FrameData data;
      areas.fill(data, eye);
      return data.wetSquare;
    };
    CHECK(squareOf(glm::vec3(0.0f)) > 0.0f);
    CHECK_NEAR(squareOf(glm::vec3(1000.0f, 0.0f, 0.0f)), 0.0f, 0.0f); // too far
    WetArea &area = engine.get<WetArea>(wet.id());
    for (const float value : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
      area.amount = value;
      CHECK_NEAR(squareOf(glm::vec3(0.0f)), 0.0f, 0.0f);
    }
    area.amount = 1.0f;
    for (const float value : {0.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
      area.size.y = value;
      CHECK_NEAR(squareOf(glm::vec3(0.0f)), 0.0f, 0.0f);
    }
    area.size.y = 1.0f;
    area.softness = std::numeric_limits<float>::quiet_NaN(); // ends in a line
    CHECK(squareOf(glm::vec3(0.0f)) > 0.0f);
    engine.getComponentManager().addInPlace<Hidden>(wet.id());
    CHECK_NEAR(squareOf(glm::vec3(0.0f)), 0.0f, 0.0f);
  });
}

// Over the four a square of the ground has room for, the small ones are left out, not the one that is everywhere
TEST_CASE(wet_area_a_large_one_leaves_no_square_dry) {
  const std::string dir = testing::tempDir("wet_large");
  steps.step(0, [&engine]() {
    engine.setWindowSize(640, 360);
    engine.setToggle(Toggle::Bloom, false);
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(2.0f, 3.0f, 2.1f), glm::vec3(2.0f, 0.0f, 2.0f));
    engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(20, 1, 20).color(0.8f, 0.6f, 0.4f)).setRoughness(1.0f);
    WetArea small;
    small.size = glm::vec3(0.3f);
    for (int i = 0; i < 6; ++i)
      engine.create("Small" + std::to_string(i), Desc().at(3.5f, 0, 0.5f + 0.4f * static_cast<float>(i)))
          .setWetArea(small);
  });
  steps.step(3, [&engine, dir]() { engine.captureScreenshot(dir + "/dry.bmp"); });
  steps.step(3, [&engine]() {
    WetArea street;
    street.size = glm::vec3(200.0f, 4.0f, 200.0f);
    engine.create("Street", Desc().at(40, 0, 0)).setWetArea(street);
  });
  steps.step(3, [&engine, dir]() { engine.captureScreenshot(dir + "/wet.bmp"); });
  steps.step(1, [dir]() {
    CHECK(readPicture(dir + "/wet.bmp").at(0.5f, 0.5f).g < readPicture(dir + "/dry.bmp").at(0.5f, 0.5f).g * 0.85f);
  });
}

TEST_CASE(wet_area_and_soft_edge_are_saved_with_the_scene) {
  const std::string file = testing::tempDir("wet_saved") + "/scene.json";
  steps.step(0, [&engine, file]() {
    engine.getEntityManager().setCreatingRuntime(false);
    GameEntity pool = engine.create("Pool", Desc("box"));
    pool.setSoftEdge(0.25f);
    WetArea area;
    area.size = glm::vec3(2.0f, 3.0f, 4.0f);
    area.amount = 0.5f;
    area.softness = 0.2f;
    area.enabled = false;
    pool.setWetArea(area);
    engine.getEntityManager().setCreatingRuntime(true);
    CHECK(engine.editing().saveScene(file));
    engine.loadScene(file);
  });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(2, [&engine]() {
    const Entity pool = engine.find("Pool").id();
    WetArea area;
    area.size = glm::vec3(2.0f, 3.0f, 4.0f);
    area.amount = 0.5f;
    area.softness = 0.2f;
    area.enabled = false;
    CHECK(engine.get<WetArea>(pool) == area);
    auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
    CHECK_NEAR(resources.getMaterial(engine.get<Model>(pool).materialHandles.front()).getSoftEdge(), 0.25f, 1e-6f);
  });
}
