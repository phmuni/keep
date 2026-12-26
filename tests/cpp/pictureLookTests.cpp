// The exposure, automatic or not, and the color grading of a scene and of its areas (foundation/pictureLook.h).

#include "components/camera.h"
#include "components/particleEmitter.h"
#include "components/skybox.h"
#include "describe.h"
#include "engine/engine.h"
#include "picture.h"
#include "systems/render/renderSystem.h"
#include "testing.h"
#include <cmath>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {
using Check = std::function<void(const Picture &)>;

// Adds steps that take a picture and hand it to `check`
void look(Engine &engine, testing::Steps &steps, const std::string &file, Check check) {
  steps.step(0, [&engine, file] { engine.captureScreenshot(file, 0.0f, false); });
  steps.step(2, [file, check] { check(readPicture(file)); });
}

// What the screen shows, 0 to 255, for a color of the sky (0 to 1) that many stops brighter; below the highlights
float shown(float sky, float stops) { return 255.0f * std::pow(std::pow(sky, 2.2f) * std::exp2(stops), 1.0f / 2.2f); }
// The stops that bring that color of the sky to the middle gray
float suits(float sky) { return std::log2(0.18f) - 2.2f * std::log2(sky); }

glm::vec3 middle(const Picture &picture) { return picture.at(0.5f, 0.5f); }

void automatic(Engine &engine, float minimum = -2.0f, float maximum = 2.0f) {
  Exposure exposure;
  exposure.automatic = true;
  exposure.minimum = minimum;
  exposure.maximum = maximum;
  engine.graphics().setExposure(exposure);
}
} // namespace

TEST_CASE(exposure_compensation_is_in_stops) {
  const std::string dir = testing::tempDir("exposure_compensation");
  steps.step(3, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.5f)); });
  look(engine, steps, dir + "/plain.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 127.5f, 1.5f); });
  for (const float stops : {1.0f, -1.0f, -3.0f}) {
    steps.step(1, [&engine, stops] {
      Exposure exposure;
      exposure.compensation = stops;
      engine.graphics().setExposure(exposure);
    });
    look(engine, steps, dir + "/stops.bmp",
         [stops](const Picture &p) { CHECK_NEAR(middle(p).g, shown(0.5f, stops), 2.0f); });
  }
  // Without the gamma the scene is what the screen shows, and a stop is as much
  steps.step(1, [&engine] { engine.setToggle(Toggle::GammaCorrect, false); });
  look(engine, steps, dir + "/linear.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).g, shown(0.5f, -3.0f), 2.0f); });
}

TEST_CASE(exposure_automatic_brings_what_is_seen_to_the_middle_gray) {
  const std::string dir = testing::tempDir("exposure_automatic");
  steps.step(0, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.1f));
    automatic(engine, -10.0f, 10.0f);
  });
  steps.step(4, [] {});
  // At once: there is nothing it was used to
  look(engine, steps, dir + "/dark.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 117.0f, 4.0f); });
  // Up to its limits, and with what is added always
  steps.step(1, [&engine] {
    automatic(engine);
    Exposure exposure = engine.graphics().exposure();
    exposure.compensation = -1.0f;
    exposure.toBright = 1000.0f;
    engine.graphics().setExposure(exposure);
  });
  steps.step(5, [] {});
  look(engine, steps, dir + "/limited.bmp",
       [](const Picture &p) { CHECK_NEAR(middle(p).r, shown(0.1f, 2.0f - 1.0f), 2.0f); });
  // Off again: as it was
  steps.step(1, [&engine] { engine.graphics().setExposure(Exposure()); });
  look(engine, steps, dir + "/off.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, shown(0.1f, 0.0f), 1.5f); });
}

// As eyes: some moments to get used to it, longer in the dark; and none after a cut
TEST_CASE(exposure_automatic_takes_its_time) {
  const std::string dir = testing::tempDir("exposure_time");
  const float bright = 0.8f, dark = 0.2f;
  steps.step(0, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.2f));
    automatic(engine, -10.0f, 10.0f);
  });
  const auto after = [](float from, float to, float perSecond, float seconds) {
    return to + (from - to) * std::exp(-perSecond * seconds);
  };
  steps.step(15, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.8f)); });
  steps.step(30, [] {});
  look(engine, steps, dir + "/half.bmp", [=](const Picture &p) { // half a second, give or take a frame or two
    const float low = shown(bright, after(suits(dark), suits(bright), 3.0f, 33.0f / 60.0f));
    CHECK(middle(p).r > low - 4.0f && middle(p).r < 175.0f);
    CHECK(middle(p).r > 125.0f); // still dazzled
  });
  steps.step(150, [] {});
  look(engine, steps, dir + "/used.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 117.0f, 4.0f); });
  steps.step(0, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.2f)); });
  steps.step(60, [] {});
  look(engine, steps, dir + "/dark.bmp", [=](const Picture &p) {
    CHECK_NEAR(middle(p).r, shown(dark, after(suits(bright), suits(dark), 1.0f, 1.0f)), 6.0f);
  });
  steps.step(0, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.8f));
    engine.getSystemManager().getSystem<RenderSystem>().invalidateTemporalHistory();
  });
  look(engine, steps, dir + "/cut.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 117.0f, 4.0f); });
}

// Made automatic while a place is seen (the border of an area with no blend): from what was shown, not at once
TEST_CASE(exposure_automatic_begins_from_what_was_shown) {
  const std::string dir = testing::tempDir("exposure_begins");
  steps.step(0, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.2f)); });
  for (int round = 0; round < 2; ++round) { // the second: off and on again
    steps.step(30, [&engine] { automatic(engine, -10.0f, 10.0f); });
    look(engine, steps, dir + "/first.bmp",
         [](const Picture &p) { CHECK(middle(p).r > 50.0f && middle(p).r < 58.0f); }); // 51 with no stops
    steps.step(60, [] {});
    look(engine, steps, dir + "/later.bmp", [](const Picture &p) {
      const float later = shown(0.2f, suits(0.2f) * (1.0f - std::exp(-1.0f)));
      CHECK_NEAR(middle(p).r, later, 6.0f);
    });
    steps.step(1, [&engine] { engine.graphics().setExposure(Exposure()); });
    look(engine, steps, dir + "/off.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 51.0f, 1.5f); });
  }
}

// The targets are made again, the scene is shown at another size, and it goes on as it was
TEST_CASE(exposure_automatic_goes_on_through_other_settings) {
  const std::string dir = testing::tempDir("exposure_settings");
  steps.step(0, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.1f));
    automatic(engine, -10.0f, 10.0f);
  });
  steps.step(20, [] {});
  const std::vector<std::function<void()>> changes = {
      [&engine] { engine.graphics().setFxaa(true); }, [&engine] { engine.graphics().setMsaa(4); },
      [&engine] { engine.graphics().setMsaa(0); }, [&engine] { engine.graphics().setRenderScale(0.6f); },
      [&engine] { engine.graphics().setTaa(true); }};
  for (const auto &change : changes) {
    steps.step(1, change);
    look(engine, steps, dir + "/changed.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 117.0f, 4.0f); });
  }
}

// A lamp in a dark place, or a black screen, does not decide for the rest
TEST_CASE(exposure_automatic_leaves_out_what_is_small_or_black) {
  const std::string dir = testing::tempDir("exposure_left_out");
  auto alone = std::make_shared<float>(0.0f);
  steps.step(0, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.3f));
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 0, 8), glm::vec3(0));
    automatic(engine, -10.0f, 10.0f);
  });
  look(engine, steps, dir + "/alone.bmp", [alone](const Picture &p) { *alone = p.at(0.05f, 0.5f).r; });
  steps.step(0, [&engine] {
    GameEntity lamp = engine.create("Lamp", Desc("box").at(0, 0, 0).size(0.8f));
    lamp.setEmission(glm::vec3(1.0f), 500.0f);
    engine.setToggle(Toggle::Bloom, false);
  });
  steps.step(150, [] {});
  look(engine, steps, dir + "/lamp.bmp", [alone](const Picture &p) {
    CHECK_NEAR(p.at(0.05f, 0.5f).r, *alone, 6.0f);
    CHECK(middle(p).r > 240.0f);
  });
  // Black, for longer than it takes to get used to anything: it is as it was before, not at its brightest
  steps.step(0, [&engine] { engine.find("Lamp").destroy(); });
  steps.step(0, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.0f)); });
  steps.step(120, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.3f)); });
  look(engine, steps, dir + "/back.bmp", [alone](const Picture &p) { CHECK_NEAR(p.at(0.05f, 0.5f).r, *alone, 8.0f); });
}

// What glows is what is bright as it is shown
TEST_CASE(exposure_decides_what_blooms) {
  const std::string dir = testing::tempDir("exposure_bloom");
  steps.step(3, [&engine] {
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 0, 8), glm::vec3(0));
    GameEntity lamp = engine.create("Lamp", Desc("box").at(0, 0, 0).size(2));
    lamp.setColor(glm::vec3(0.0f));
    lamp.setEmission(glm::vec3(1.0f), 0.7f); // below what blooms
  });
  const auto beside = [](const Picture &p) { // the brightest of a row, outside the box
    float most = 0.0f;
    for (float x = 0.02f; x < 0.35f; x += 0.01f)
      most = std::max(most, p.at(x, 0.5f).r);
    return most;
  };
  look(engine, steps, dir + "/plain.bmp", [beside](const Picture &p) { CHECK(beside(p) < 3.0f); });
  steps.step(1, [&engine] {
    Exposure exposure;
    exposure.compensation = 4.0f;
    engine.graphics().setExposure(exposure);
  });
  look(engine, steps, dir + "/bright.bmp", [beside](const Picture &p) { CHECK(beside(p) > 12.0f); });
  // Without the gamma a stop is less in the scene's values, for the bloom too
  steps.step(1, [&engine] {
    engine.setToggle(Toggle::GammaCorrect, false);
    Exposure exposure;
    exposure.compensation = 1.0f; // 0.96: still below what blooms (1.4 if it were twice)
    engine.graphics().setExposure(exposure);
  });
  look(engine, steps, dir + "/linear.bmp", [beside](const Picture &p) { CHECK(beside(p) < 3.0f); });
}

TEST_CASE(grading_changes_the_colors_of_the_picture) {
  const std::string dir = testing::tempDir("grading");
  const auto set = [&engine](ColorGrading grading) { engine.graphics().setColorGrading(grading); };
  steps.step(3, [&engine] { engine.graphics().setSkyColor(glm::vec3(0.6f, 0.4f, 0.2f)); });
  auto plain = std::make_shared<glm::vec3>(0.0f);
  look(engine, steps, dir + "/plain.bmp", [plain](const Picture &p) {
    *plain = middle(p);
    CHECK_NEAR(plain->r, 153.0f, 1.5f);
  });
  const auto with = [&](const std::string &name, const ColorGrading &grading, std::function<void(glm::vec3)> check) {
    steps.step(1, [set, grading] { set(grading); });
    look(engine, steps, dir + "/" + name + ".bmp", [check](const Picture &p) { check(middle(p)); });
  };
  ColorGrading grading;
  grading.saturation = 0.0f;
  with("gray", grading, [](glm::vec3 c) {
    CHECK_NEAR(c.r, c.g, 1.0f);
    CHECK_NEAR(c.g, c.b, 1.0f);
    CHECK(c.g > 100.0f && c.g < 125.0f);
  });
  grading = {};
  grading.temperature = -1.0f;
  with("cold", grading, [plain](glm::vec3 c) { CHECK(c.r < plain->r - 10.0f && c.b > plain->b + 5.0f); });
  grading = {};
  grading.tint = 1.0f;
  with("magenta", grading, [plain](glm::vec3 c) { CHECK(c.g < plain->g - 5.0f && c.r > plain->r); });
  grading = {};
  grading.contrast = 2.0f;
  with("contrast", grading, [plain](glm::vec3 c) { CHECK(c.r > plain->r + 20.0f && c.b < 5.0f); });
  grading = {};
  grading.midtones = glm::vec3(0.5f, 1.0f, 1.0f);
  grading.shadows = glm::vec3(1.0f, 1.0f, 1.0f);
  with("midtones", grading, [plain](glm::vec3 c) {
    CHECK(c.r < plain->r - 30.0f);
    CHECK_NEAR(c.g, plain->g, 1.5f);
  });
  with("back", ColorGrading(), [plain](glm::vec3 c) { CHECK_NEAR(glm::distance(c, *plain), 0.0f, 0.01f); });
}

// What glows is graded with the light around it: with no saturation both are gray, on every way to the screen
TEST_CASE(grading_goes_over_the_bloom) {
  const std::string dir = testing::tempDir("grading_bloom");
  const glm::vec2 beside(0.5f, 0.5f), halo(0.57f, 0.5f), away(0.03f, 0.03f);
  steps.step(3, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.02f));
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 0, 8), glm::vec3(0));
    GameEntity ball = engine.create("Ball", Desc("sphere").size(1.2f));
    ball.setColor(glm::vec3(0.0f));
    ball.setEmission(glm::vec3(1.0f, 0.4f, 0.1f), 8.0f);
  });
  for (const bool gamma : {true, false}) {
    steps.step(2, [&engine, gamma] {
      engine.setToggle(Toggle::GammaCorrect, gamma);
      engine.graphics().setColorGrading(ColorGrading());
    });
    look(engine, steps, dir + "/colored.bmp", [=](const Picture &p) {
      CHECK(p.at(halo.x, halo.y).r > p.at(halo.x, halo.y).b + 10.0f);
      CHECK(p.at(halo.x, halo.y).r > p.at(away.x, away.y).r + 10.0f);
    });
    steps.step(2, [&engine] {
      ColorGrading grading;
      grading.saturation = 0.0f;
      engine.graphics().setColorGrading(grading);
    });
    auto straight = std::make_shared<glm::vec3>(0.0f);
    const auto gray = [=](const Picture &p) {
      for (const glm::vec2 &at : {beside, halo})
        CHECK_NEAR(p.at(at.x, at.y).r, p.at(at.x, at.y).b, 1.0f);
      CHECK(p.at(halo.x, halo.y).r > p.at(away.x, away.y).r + 5.0f);
    };
    look(engine, steps, dir + "/straight.bmp", [=](const Picture &p) {
      gray(p);
      *straight = p.at(halo.x, halo.y);
    });
    // FXAA is by way of the display target, where the last pass is another one
    steps.step(2, [&engine] { engine.graphics().setFxaa(true); });
    look(engine, steps, dir + "/composite.bmp", [=](const Picture &p) {
      gray(p);
      CHECK_NEAR(glm::distance(p.at(halo.x, halo.y), *straight), 0.0f, 2.5f);
    });
    steps.step(2, [&engine] { // sharpened, before it is graded
      engine.graphics().setFxaa(false);
      engine.graphics().setTaa(true);
    });
    look(engine, steps, dir + "/sharpened.bmp", gray);
    steps.step(2, [&engine] { engine.graphics().setTaa(false); });
  }
}

// It is the last thing done, whatever the frame goes through before: FXAA, a scaled picture, particles over it
TEST_CASE(grading_is_the_same_on_every_way_to_the_screen) {
  const std::string dir = testing::tempDir("grading_ways");
  steps.step(3, [&engine] {
    engine.graphics().setSkyColor(glm::vec3(0.6f, 0.4f, 0.2f));
    engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 0, 8), glm::vec3(0));
    ColorGrading grading;
    grading.saturation = 0.0f;
    engine.graphics().setColorGrading(grading);
    Exposure exposure;
    exposure.compensation = -1.0f;
    engine.graphics().setExposure(exposure);
  });
  auto straight = std::make_shared<glm::vec3>(0.0f);
  const auto same = [straight](const Picture &p) {
    CHECK_NEAR(glm::distance(p.at(0.1f, 0.1f), *straight), 0.0f, 2.5f);
  };
  look(engine, steps, dir + "/straight.bmp", [straight](const Picture &p) {
    *straight = p.at(0.1f, 0.1f);
    CHECK_NEAR(straight->r, straight->b, 1.0f);
  });
  steps.step(2, [&engine] { engine.graphics().setFxaa(true); });
  look(engine, steps, dir + "/fxaa.bmp", same);
  steps.step(2, [&engine] {
    engine.graphics().setFxaa(false);
    engine.graphics().setTaa(true);
    engine.graphics().setRenderScale(0.6f);
  });
  look(engine, steps, dir + "/taau.bmp", same);
  steps.step(2, [&engine] {
    engine.graphics().setTaa(false);
    engine.graphics().setFsr(true);
  });
  look(engine, steps, dir + "/fsr.bmp", same);
  steps.step(3, [&engine] {
    GameEntity emitter = engine.create("Emitter");
    ParticleEmitter settings;
    settings.emitRate = 0.0f;
    settings.gravity = glm::vec3(0.0f);
    settings.sizeDecay = 0.0f;
    Particle particle;
    particle.life = particle.maxLife = 1000.0f;
    particle.size = 2.0f;
    settings.startColor = settings.endColor = glm::vec4(1.0f, 0.2f, 0.0f, 1.0f);
    settings.additiveBlending = false;
    settings.particles.push_back(particle);
    *emitter.addParticles() = settings;
  });
  look(engine, steps, dir + "/particle.bmp", [same](const Picture &p) {
    same(p);
    CHECK_NEAR(middle(p).r, middle(p).b, 1.5f); // it lost its color too
    CHECK(glm::distance(middle(p), p.at(0.1f, 0.1f)) > 8.0f);
  });
}

// An area's own come in over its border, automatic or not on either side
TEST_CASE(picture_look_of_an_area_blends_in) {
  steps.step(0, [&engine] {
    (void)engine;
    SceneWorld world;
    SceneArea cave;
    cave.scene = "cave.json";
    cave.hasBounds = true;
    cave.min = glm::vec3(0.0f);
    cave.max = glm::vec3(10.0f);
    cave.environment.enabled = true;
    cave.environment.blendDistance = 10.0f;
    cave.environment.overrideExposure = true;
    cave.environment.exposure = {true, 1.0f, -1.0f, 6.0f, 3.0f, 0.5f};
    cave.environment.overrideGrading = true;
    cave.environment.grading.saturation = 0.5f;
    SceneArea shrine = cave;
    shrine.scene = "shrine.json";
    shrine.min = glm::vec3(4.0f, 0.0f, 0.0f);
    shrine.max = glm::vec3(8.0f, 10.0f, 10.0f);
    shrine.environment.blendDistance = 0.0f;
    shrine.environment.priority = 2;
    shrine.environment.exposure = {};
    shrine.environment.grading.saturation = 2.0f;
    world.areas = {shrine, cave};

    CHECK_NEAR(evaluateAreaEnvironment(world, glm::vec3(-20, 5, 5)).exposureWeight, 0.0f, 1e-6f);
    const ResolvedAreaEnvironment edge = evaluateAreaEnvironment(world, glm::vec3(-5, 5, 5));
    CHECK_NEAR(edge.exposureWeight, 0.5f, 1e-4f);
    CHECK_NEAR(edge.gradingWeight, 0.5f, 1e-4f);
    // Into a scene that is not automatic: half of it, up to the limits of the side that is
    const BlendedExposure half = mix(BlendedExposure(Exposure()), edge.exposure, edge.exposureWeight);
    CHECK_NEAR(half.automatic, 0.5f, 1e-4f);
    CHECK_NEAR(half.settings.maximum, 6.0f, 1e-4f);
    CHECK_NEAR(half.settings.minimum, -1.0f, 1e-4f);
    CHECK_NEAR(half.settings.compensation, 0.5f, 1e-4f);
    CHECK_NEAR(mix(ColorGrading(), edge.grading, edge.gradingWeight).saturation, 0.75f, 1e-4f);
    const ResolvedAreaEnvironment in = evaluateAreaEnvironment(world, glm::vec3(6, 5, 5));
    CHECK_NEAR(in.exposure.automatic, 0.0f, 1e-6f);
    CHECK_NEAR(in.exposure.settings.compensation, 0.0f, 1e-6f);
    CHECK_NEAR(in.grading.saturation, 2.0f, 1e-6f);
  });
}

TEST_CASE(picture_look_of_an_area_shows_while_in_it) {
  const std::string dir = testing::tempDir("picture_look_area");
  const auto write = [&dir](const std::string &name, const std::string &text) {
    std::ofstream(dir + "/" + name) << text;
    return dir + "/" + name;
  };
  const std::string area = write("area.json", R"({"format":"keep-scene","version":3,"kind":"area","entities":[]})");
  const std::string bad = write("bad.json", R"({"format":"keep-scene","version":3,"kind":"area","entities":[]})");
  const std::string box = R"(","load":"always","bounds":{"min":[-5,-5,-5],"max":[5,5,5]},"environment":)";
  const std::string scene =
      write("main.json", R"({"format":"keep-scene","version":3,"areas":[{"scene":")" + area + box +
                             R"({"blendDistance":10,"exposure":{"compensation":-2},"grading":{"saturation":0}}},)" +
                             R"({"scene":")" + bad + box +
                             R"({"exposure":{"compensation":"much"},"grading":{"shadows":[1]}}}],)" +
                             R"("entities":[{"name":"Sky","components":{"Skybox":{"color":[0.6,0.4,0.2],)" +
                             R"("exposure":7,"grading":{"midtones":null}}}},)" +
                             R"({"name":"Camera","components":{"Transform":{},"Camera":{"active":true}}}]})");
  engine.loadScene(scene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  const auto stand = [&engine](float x) {
    engine.get<Camera>(engine.find("Camera").id()).lookAt(glm::vec3(x, 0, 0), glm::vec3(x, 0, -10));
  };
  steps.step(3, [&engine, stand] {
    const SceneWorld &world = engine.getEntityManager().findScene(engine.getEntityManager().activeScene())->world;
    CHECK_EQ(world.areas.size(), size_t(2));
    CHECK(world.areas[0].environment.overrideExposure && world.areas[0].environment.overrideGrading);
    CHECK(!world.areas[1].environment.overrideExposure && !world.areas[1].environment.overrideGrading);
    stand(0.0f);
  });
  look(engine, steps, dir + "/in.bmp", [](const Picture &p) {
    CHECK_NEAR(middle(p).r, middle(p).b, 1.0f);
    CHECK(middle(p).r < 70.0f);
  });
  steps.step(2, [stand] { stand(30.0f); });
  look(engine, steps, dir + "/out.bmp", [](const Picture &p) { CHECK_NEAR(middle(p).r, 153.0f, 1.5f); });
  steps.step(2, [stand] { stand(10.0f); }); // half way
  look(engine, steps, dir + "/edge.bmp", [](const Picture &p) {
    CHECK(middle(p).r > middle(p).b + 15.0f);
    CHECK(middle(p).r > 85.0f && middle(p).r < 130.0f);
  });
}

TEST_CASE(picture_look_is_kept_in_the_scene_and_clamped) {
  const std::string file = testing::tempDir("picture_look_saved") + "/scene.json";
  steps.step(1, [&engine, file] {
    const float nan = std::numeric_limits<float>::quiet_NaN(), infinite = std::numeric_limits<float>::infinity();
    engine.graphics().setExposure({true, nan, 5.0f, -5.0f, infinite, -1.0f});
    const Exposure exposure = engine.graphics().exposure();
    CHECK(exposure == (Exposure{true, 0.0f, 5.0f, 5.0f, 3.0f, 0.0f}));
    engine.graphics().setColorGrading({-1.0f, nan, 9.0f, -9.0f, glm::vec3(nan), glm::vec3(99.0f), glm::vec3(-1.0f)});
    const ColorGrading grading = engine.graphics().colorGrading();
    CHECK(grading == (ColorGrading{0.0f, 1.0f, 1.0f, -1.0f, glm::vec3(1.0f), glm::vec3(4.0f), glm::vec3(0.0f)}));
    // Written to by hand (the editor, a script's component): drawn and saved within the limits all the same
    engine.get<Skybox>(engine.find("Sky").id()).grading.contrast = nan;
    CHECK(testing::saveWholeScene(engine, file));
    engine.loadScene(file);
  });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  steps.step(1, [&engine] {
    CHECK(engine.graphics().exposure() == (Exposure{true, 0.0f, 5.0f, 5.0f, 3.0f, 0.0f}));
    CHECK_NEAR(engine.graphics().colorGrading().tint, -1.0f, 1e-6f);
    CHECK_NEAR(engine.graphics().colorGrading().contrast, 1.0f, 1e-6f);
  });
}
