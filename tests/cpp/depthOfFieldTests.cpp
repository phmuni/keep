// Depth of field: what the camera has out of focus is blurred (CameraFocus, rendering/depthOfField.h), what sets it
// (GameCamera::setFocus, the scene's camera) and the player's option. In a cutscene: cutsceneTests.cpp.

#include "components/camera.h"
#include "components/componentJson.h"
#include "components/model.h"
#include "components/particleEmitter.h"
#include "components/skybox.h"
#include "components/trail.h"
#include "describe.h"
#include "editor/editorUISystem.h"
#include "engine/engine.h"
#include "engine/playerSettings.h"
#include "foundation/jsonFile.h"
#include "frozenSteps.h"
#include "picture.h"
#include "rendering/depthOfField.h"
#include "rendering/resources/material.h"
#include "systems/app/cameraSystem.h"
#include "systems/app/stateSystem.h"
#include "systems/app/windowSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include "systems/render/trailSystem.h"
#include "testing.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {
using Check = std::function<void(const Picture &)>;

// Adds steps that take a picture and hand it to `check`
void look(Engine &engine, testing::Steps &steps, const std::string &file, Check check) {
  steps.step(0, [&engine, file] { engine.captureScreenshot(file, 0.0f, false); });
  steps.step(2, [file, check] { check(readPicture(file)); });
}

RenderSystem &renderer(Engine &engine) { return engine.getSystemManager().getSystem<RenderSystem>(); }

// At the origin, looking down -Z at a black sky, so every light pixel is one of the white boxes of the test. The
// picture has the same pixels on any screen, as a blur is a share of its height and the tests count how many it takes.
void darkView(Engine &engine) {
  const float density = SDL_GetWindowPixelDensity(engine.getSystemManager().getSystem<WindowSystem>().getWindow());
  engine.setWindowSize(static_cast<int>(640.0f / density), static_cast<int>(360.0f / density));
  engine.camera().lookAt(glm::vec3(0), glm::vec3(0, 0, -1));
  engine.camera().setFov(60.0f);
  engine.graphics().setSkyColor(glm::vec3(0));
}
GameEntity white(Engine &engine, const std::string &name, const glm::vec3 &at, float size) {
  GameEntity box = engine.create(name, Desc("box").at(at.x, at.y, at.z).size(size, size, 0.02f));
  box.setUnlit(true);
  return box;
}
// One 4 units away on the left and one 80 away on the right, seen as large
void nearAndFar(Engine &engine) {
  white(engine, "Near", glm::vec3(-1.6f, 0, -4), 1.6f);
  white(engine, "Far", glm::vec3(32, 0, -80), 32.0f);
}

// How many pixels an edge takes from dark to light, along the middle row between two places
int edge(const Picture &picture, float from, float to, float full = 204.0f) {
  int between = 0;
  for (int x = static_cast<int>(from * static_cast<float>(picture.width)),
           end = static_cast<int>(to * static_cast<float>(picture.width));
       x < end; ++x) {
    const float light = picture.at((static_cast<float>(x) + 0.5f) / static_cast<float>(picture.width), 0.5f).g;
    between += light > full * 0.06f && light < full * 0.94f ? 1 : 0;
  }
  return between;
}
// The inner edges of the two: at 0.4 and 0.6 of the way
int nearEdge(const Picture &picture) { return edge(picture, 0.30f, 0.48f); }
int farEdge(const Picture &picture) { return edge(picture, 0.52f, 0.70f); }
// (what is white is shown as 204)
constexpr int kSharp = 4;    // an edge that is antialiased, at most
constexpr int kBlurred = 10; // one out of focus, at least

float most(const Picture &a, const Picture &b) {
  float difference = a.pixels.size() == b.pixels.size() ? 0.0f : 255.0f;
  for (size_t i = 0; difference < 255.0f && i < a.pixels.size(); ++i)
    for (int c = 0; c < 3; ++c)
      difference = std::max(difference, std::abs(a.pixels[i][c] - b.pixels[i][c]));
  return difference;
}
} // namespace

TEST_CASE(focus_values_are_kept_within_what_can_be_shown) {
  const float nan = std::numeric_limits<float>::quiet_NaN(), endless = std::numeric_limits<float>::infinity();
  CHECK((CameraFocus{nan, nan}.clamped() == CameraFocus{10.0f, 0.0f}));
  CHECK((CameraFocus{-3.0f, 7.0f}.clamped() == CameraFocus{0.01f, 1.0f}));
  CHECK((CameraFocus{endless, -1.0f}.clamped() == CameraFocus{10.0f, 0.0f}));
  // From and to a view that is all sharp the distance is the other's
  CHECK((mix(CameraFocus{3.0f, 0.0f}, CameraFocus{8.0f, 1.0f}, 0.5f) == CameraFocus{8.0f, 0.5f}));
  CHECK((mix(CameraFocus{8.0f, 1.0f}, CameraFocus{3.0f, 0.0f}, 0.25f) == CameraFocus{8.0f, 0.75f}));
  CHECK((mix(CameraFocus{2.0f, 1.0f}, CameraFocus{4.0f, 0.5f}, 0.5f) == CameraFocus{3.0f, 0.75f}));
  // As wide a share of the picture whatever its size; too little to be seen is none
  CHECK_NEAR(DepthOfField::lens({5.0f, 1.0f}, 1440).y, DepthOfField::lens({5.0f, 1.0f}, 720).y * 2.0f, 1e-4f);
  CHECK(DepthOfField::shows({5.0f, 0.5f}, 720));
  CHECK(!DepthOfField::shows({5.0f, 0.0f}, 720) && !DepthOfField::shows({5.0f, 0.01f}, 720));

  CameraFocus read = nlohmann::json{{"distance", 4}, {"blur", 0.5}}.get<CameraFocus>();
  CHECK((read == CameraFocus{4.0f, 0.5f}));
  Camera camera;
  camera.focus = read;
  CHECK((nlohmann::json(camera).get<Camera>().focus == read));
  CHECK((nlohmann::json::object().get<Camera>().focus == CameraFocus())); // a scene from before
}

TEST_CASE(focus_blurs_what_is_nearer_or_farther) {
  const std::string dir = testing::tempDir("focus_blurs");
  auto plain = std::make_shared<Picture>();
  steps.step(3, [&engine] {
    darkView(engine);
    nearAndFar(engine);
  });
  look(engine, steps, dir + "/plain.bmp", [=, &engine](const Picture &p) {
    *plain = p;
    CHECK(nearEdge(p) <= kSharp && farEdge(p) <= kSharp);
    CHECK(p.at(0.3f, 0.5f).g > 200.0f && p.at(0.7f, 0.5f).g > 200.0f);
    CHECK(!renderer(engine).depthOfField().holdsTextures()); // nothing is taken for what is not used
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/near.bmp", [=, &engine](const Picture &p) {
    CHECK(nearEdge(p) <= kSharp);
    CHECK(p.at(0.41f, 0.5f).g < 4.0f); // it does not shine into the dark around it, which is out of focus
    CHECK(farEdge(p) >= kBlurred);
    CHECK(p.at(0.3f, 0.5f).g > 200.0f && p.at(0.7f, 0.5f).g > 200.0f); // no light is lost or won
    engine.camera().setFocus(80.0f, 1.0f);
  });
  look(engine, steps, dir + "/far.bmp", [=, &engine](const Picture &p) {
    CHECK(nearEdge(p) >= kBlurred);
    CHECK(farEdge(p) <= kSharp);
    engine.camera().setFocus(80.0f, 0.4f);
  });
  look(engine, steps, dir + "/less.bmp", [=, &engine](const Picture &p) {
    CHECK(nearEdge(p) > kSharp && nearEdge(p) < nearEdge(readPicture(dir + "/far.bmp")));
    engine.camera().setFocus(80.0f, 0.0f);
  });
  look(engine, steps, dir + "/again.bmp", [plain](const Picture &p) { CHECK(most(p, *plain) < 1.5f); });
}

// What is sharp in front of what is not keeps its light to itself, and what is blurred in front covers its edge
TEST_CASE(focus_does_not_leak_over_what_is_sharp) {
  const std::string dir = testing::tempDir("focus_leaks");
  auto dark = std::make_shared<GameEntity>();
  steps.step(3, [&engine, dark] {
    darkView(engine);
    white(engine, "Wall", glm::vec3(0, 0, -80), 400.0f);
    *dark = engine.create("Post", Desc("box").at(0, 0, -4).size(1.6f, 1.6f, 0.02f).color(0, 0, 0));
    dark->setUnlit(true);
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/sharp.bmp", [&engine](const Picture &p) {
    CHECK(edge(p, 0.25f, 0.5f) <= kSharp);
    CHECK(p.at(0.5f, 0.5f).g < 2.0f && p.at(0.41f, 0.5f).g < 6.0f); // dark up to its edge (0.403)
    CHECK(p.at(0.396f, 0.5f).g > 200.0f);                           // and no dark halo around it
    engine.camera().setFocus(80.0f, 1.0f);
  });
  look(engine, steps, dir + "/blurred.bmp", [](const Picture &p) {
    CHECK(edge(p, 0.25f, 0.5f) >= kBlurred);
    CHECK(p.at(0.5f, 0.5f).g < 2.0f);
  });
}

// Each particle is blurred by how far it is, having no depth in the picture
TEST_CASE(focus_blurs_particles_by_their_own_distance) {
  const std::string dir = testing::tempDir("focus_particles");
  auto wide = std::make_shared<int>(0);
  auto peak = std::make_shared<float>(0.0f);
  const auto lit = [](const Picture &p) {
    int count = 0;
    for (int x = 0; x < p.width; ++x)
      count += p.at((static_cast<float>(x) + 0.5f) / static_cast<float>(p.width), 0.5f).g > 8.0f ? 1 : 0;
    return count;
  };
  steps.step(3, [&engine] {
    darkView(engine);
    GameEntity fx = engine.create("Fx", Desc("").at(0, 0, -4));
    ParticleEmitter &emitter = *fx.addParticles();
    emitter.emitRate = 0.0f;
    emitter.particleLifetime = 1000.0f;
    emitter.speed = emitter.speedVariance = emitter.spread = 0.0f;
    emitter.gravity = glm::vec3(0.0f);
    emitter.sizeDecay = 0.0f;
    emitter.size = 0.1f;
    emitter.startColor = emitter.endColor = glm::vec4(1.0f);
    fx.burst(1);
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/sharp.bmp", [=, &engine](const Picture &p) {
    *wide = lit(p);
    *peak = p.at(0.5f, 0.5f).g;
    CHECK(*wide > 4);
    engine.camera().setFocus(60.0f, 1.0f);
  });
  look(engine, steps, dir + "/blurred.bmp", [=](const Picture &p) {
    CHECK(lit(p) > *wide * 3 / 2);
    CHECK(p.at(0.5f, 0.5f).g > 8.0f && p.at(0.5f, 0.5f).g < *peak); // the same light over more
  });
}

// What hides more than half of what is behind it is blurred by how far itself is, and clear glass as what is behind it
TEST_CASE(focus_blurs_a_see_through_surface_by_what_is_seen_most) {
  const std::string dir = testing::tempDir("focus_see_through");
  auto ghost = std::make_shared<GameEntity>();
  const auto full = [](const Picture &p) { return p.at(0.3f, 0.5f).g; };
  const auto width = [full](const Picture &p) { return edge(p, 0.30f, 0.48f, full(p)); };
  steps.step(3, [&engine, ghost] {
    darkView(engine);
    *ghost = white(engine, "Ghost", glm::vec3(-1.6f, 0, -4), 1.6f);
    engine.get<Model>(ghost->id()).opacity = 0.8f;
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/ghost.bmp", [=, &engine](const Picture &p) {
    CHECK(full(p) > 100.0f);
    CHECK(width(p) <= kSharp);
    CHECK(renderer(engine).holdsSeeThroughDepth());
    engine.camera().setFocus(80.0f, 1.0f);
  });
  look(engine, steps, dir + "/ghost_out.bmp", [=, &engine](const Picture &p) {
    CHECK(width(p) >= kBlurred);
    engine.get<Model>(ghost->id()).opacity = 0.3f;
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/glass.bmp", [=, &engine](const Picture &p) {
    CHECK(full(p) > 40.0f);
    CHECK(width(p) >= kBlurred); // the sky behind it is out of focus
    engine.get<Model>(ghost->id()).opacity = 0.8f;
    white(engine, "Post", glm::vec3(-0.8f, 0, -2), 0.8f); // hides it, and is not in focus
  });
  look(engine, steps, dir + "/hidden.bmp", [=](const Picture &p) { CHECK(width(p) >= kBlurred); });
}

// Where two that are both out of focus meet, a slanted edge stays straight: no steps of the pixels it is made of
TEST_CASE(focus_blurs_a_slanted_edge_evenly) {
  const std::string dir = testing::tempDir("focus_slanted");
  steps.step(3, [&engine] {
    darkView(engine);
    // The lower half of the view, with an edge that climbs 1 in 30, and the sky behind it
    GameEntity floor = white(engine, "Floor", glm::vec3(0, -50, -80), 100.0f);
    floor.setScale(glm::vec3(300, 100, 0.02f));
    floor.setRotation(glm::vec3(0, 0, 1.9f));
    white(engine, "Post", glm::vec3(-10, 0, -30), 2.0f); // in focus: there is an edge to keep, elsewhere
    engine.camera().setFocus(30.0f, 1.0f);
  });
  look(engine, steps, dir + "/edge.bmp", [](const Picture &p) {
    constexpr float level = 24.0f; // in the soft fringe, where steps show most
    // How high it is as bright, in each column
    std::vector<float> heights;
    for (int x = p.width / 2; x < p.width * 9 / 10; ++x) {
      int y = 0;
      while (y < p.height - 1 && p.pixels[static_cast<size_t>(y * p.width + x)].g < level)
        ++y;
      const float above = p.pixels[static_cast<size_t>(std::max(y - 1, 0) * p.width + x)].g;
      const float here = p.pixels[static_cast<size_t>(y * p.width + x)].g;
      heights.push_back(static_cast<float>(y) - (here - level) / std::max(here - above, 1.0f));
    }
    const float count = static_cast<float>(heights.size() - 1), climbs = (heights.back() - heights.front()) / count;
    CHECK(std::abs(climbs) > 0.01f);
    // Off its own mean around, so that it need not be straight as a whole
    float worst = 0.0f;
    for (size_t i = 40; i + 40 < heights.size(); ++i) {
      float mean = 0.0f;
      for (size_t j = i - 40; j <= i + 40; ++j)
        mean += heights[j] / 81.0f;
      worst = std::max(worst, std::abs(heights[i] - mean));
    }
    CHECK(worst < 0.65f); // (0.8 with one pixel at a time)
  });
}

// It costs a pass and a texture only where there is one
TEST_CASE(focus_takes_nothing_for_clear_glass) {
  auto glass = std::make_shared<GameEntity>();
  steps.step(3, [&engine, glass] {
    darkView(engine);
    *glass = white(engine, "Glass", glm::vec3(0, 0, -4), 1.6f);
    engine.get<Model>(glass->id()).opacity = 0.3f;
    engine.camera().setFocus(4.0f, 1.0f);
  });
  steps.step(4, [&engine, glass] {
    CHECK(renderer(engine).depthOfField().holdsTextures());
    CHECK(!renderer(engine).holdsSeeThroughDepth());
    engine.get<Model>(glass->id()).opacity = 0.8f;
  });
  steps.step(4, [&engine] {
    CHECK(renderer(engine).holdsSeeThroughDepth());
    engine.camera().setFocus(4.0f, 0.0f);
  });
  steps.step(20, [&engine] { CHECK(renderer(engine).holdsSeeThroughDepth()); }); // it may be back at any moment
  steps.step(320, [&engine] {
    CHECK(!renderer(engine).depthOfField().holdsTextures());
    CHECK(!renderer(engine).holdsSeeThroughDepth());
  });
}

// It is let go when what needed it is gone, though something is still blurred
TEST_CASE(focus_lets_go_of_the_see_through_depth_by_itself) {
  auto ghost = std::make_shared<GameEntity>();
  steps.step(3, [&engine, ghost] {
    darkView(engine);
    white(engine, "Far", glm::vec3(0, 0, -80), 32.0f);
    *ghost = white(engine, "Ghost", glm::vec3(-1, 0, -4), 1.0f);
    engine.get<Model>(ghost->id()).opacity = 0.8f;
    engine.camera().setFocus(4.0f, 1.0f);
  });
  steps.step(4, [&engine, ghost] {
    CHECK(renderer(engine).holdsSeeThroughDepth());
    ghost->destroy();
  });
  steps.step(20, [&engine] { CHECK(renderer(engine).holdsSeeThroughDepth()); });
  steps.step(320, [&engine] {
    CHECK(!renderer(engine).holdsSeeThroughDepth());
    CHECK(renderer(engine).depthOfField().holdsTextures());
  });
}

// With a shader of its own, and with holes: where there is something it is by its own distance, elsewhere nothing is
TEST_CASE(focus_blurs_see_through_shaders_and_holes) {
  const std::string dir = testing::tempDir("focus_shaders");
  const std::string shader = dir + "/half.glsl";
  // White on its left half, nothing on its right one
  CHECK(JsonFile::writeText(shader, "void surface(inout Surface s) { s.alpha = s.worldPos.x < -1.6 ? 1.0 : 0.0; }\n"));
  auto box = std::make_shared<GameEntity>();
  steps.step(3, [&engine, box, shader] {
    darkView(engine);
    white(engine, "Far", glm::vec3(32, 0, -80), 32.0f);
    *box = white(engine, "Box", glm::vec3(-1.6f, 0, -4), 1.6f);
    box->setShader(shader);
    engine.get<Model>(box->id()).opacity = 0.8f;
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/custom.bmp", [=, &engine](const Picture &p) {
    CHECK(renderer(engine).holdsSeeThroughDepth());
    CHECK(p.at(0.22f, 0.5f).g > 100.0f && p.at(0.35f, 0.5f).g < 4.0f);
    CHECK(edge(p, 0.22f, 0.36f, p.at(0.22f, 0.5f).g) <= kSharp);
    CHECK(farEdge(p) >= kBlurred);
    box->setShader("");
    ResourceSystem &resources = engine.getSystemManager().getSystem<ResourceSystem>();
    for (uint32_t material : engine.get<Model>(box->id()).materialHandles)
      resources.getMaterial(material).setAlphaMode(AlphaMode::Mask);
  });
  look(engine, steps, dir + "/holes.bmp", [](const Picture &p) {
    CHECK(p.at(0.3f, 0.5f).g > 100.0f);
    CHECK(edge(p, 0.30f, 0.48f, p.at(0.3f, 0.5f).g) <= kSharp);
  });
}

// A ribbon is made wider and softer by how far it is, and is as it was where it is in focus
TEST_CASE(focus_blurs_trails_by_their_own_distance) {
  const std::string dir = testing::tempDir("focus_trails");
  auto plain = std::make_shared<Picture>();
  // How many pixels of a column, or of a row, it is on
  const auto tall = [](const Picture &p) {
    int count = 0;
    for (int y = 0; y < p.height; ++y)
      count += p.at(0.5f, (static_cast<float>(y) + 0.5f) / static_cast<float>(p.height)).g > 3.0f ? 1 : 0;
    return count;
  };
  const auto wide = [](const Picture &p) {
    int count = 0;
    for (int x = 0; x < p.width; ++x)
      count += p.at((static_cast<float>(x) + 0.5f) / static_cast<float>(p.width), 0.48f).g > 3.0f ? 1 : 0;
    return count;
  };
  steps.step(3, [&engine] {
    darkView(engine);
    GameEntity blade = engine.create("Blade", Desc("").at(-1, 0, -4));
    Trail &trail = *blade.addTrail();
    trail.start = glm::vec3(0, -0.1f, 0);
    trail.tip = glm::vec3(0, 0.2f, 0);
    trail.lifetime = 1000.0f;
    trail.startColor = trail.endColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.6f);
    TrailSystem &system = engine.getSystemManager().getSystem<TrailSystem>();
    for (int i = 0; i <= 20; ++i) {
      blade.setPosition(glm::vec3(-1.0f + 0.1f * static_cast<float>(i), 0, -4));
      system.update(1.0f / 60.0f);
    }
    trail.active = false;
  });
  look(engine, steps, dir + "/plain.bmp", [=, &engine](const Picture &p) {
    *plain = p;
    CHECK(tall(p) > 8 && wide(p) > 40);
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/sharp.bmp", [=, &engine](const Picture &p) {
    CHECK(most(p, *plain) < 1.5f);
    engine.camera().setFocus(80.0f, 1.0f);
  });
  look(engine, steps, dir + "/blurred.bmp", [=, &engine](const Picture &p) {
    CHECK(tall(p) >= tall(*plain) + kBlurred);
    CHECK(wide(p) >= wide(*plain) + kBlurred / 2); // its ends too
    float peak = 0.0f, before = 0.0f;
    for (int y = 0; y < 200; ++y) {
      peak = std::max(peak, p.at(0.5f, static_cast<float>(y) / 200.0f).g);
      before = std::max(before, plain->at(0.5f, static_cast<float>(y) / 200.0f).g);
    }
    CHECK(peak > 8.0f && peak < before); // the same light over more
    engine.graphics().setDepthOfField(false);
  });
  look(engine, steps, dir + "/off.bmp", [=](const Picture &p) { CHECK(most(p, *plain) < 1.5f); });
}

// One that turns about its own middle goes nowhere, and has a ribbon all the same
TEST_CASE(focus_blurs_the_trail_of_what_spins) {
  const std::string dir = testing::tempDir("focus_spin");
  auto sharp = std::make_shared<float>(0.0f);
  const auto light = [](const Picture &p) {
    float sum = 0.0f;
    for (const glm::vec3 &pixel : p.pixels)
      sum += pixel.g;
    return sum / static_cast<float>(p.pixels.size());
  };
  steps.step(3, [&engine] {
    darkView(engine);
    GameEntity staff = engine.create("Staff", Desc("").at(0, 0, -4));
    Trail &trail = *staff.addTrail();
    trail.start = glm::vec3(-1, 0, 0);
    trail.tip = glm::vec3(1, 0, 0);
    trail.lifetime = 1000.0f;
    trail.startColor = trail.endColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.6f);
    TrailSystem &system = engine.getSystemManager().getSystem<TrailSystem>();
    for (int i = 0; i <= 20; ++i) {
      staff.setRotation(glm::vec3(0, 0, 6.0f * static_cast<float>(i)));
      system.update(1.0f / 60.0f);
    }
    trail.active = false;
  });
  look(engine, steps, dir + "/sharp.bmp", [=, &engine](const Picture &p) {
    *sharp = light(p);
    CHECK(*sharp > 1.0f);
    engine.camera().setFocus(80.0f, 0.4f);
  });
  look(engine, steps, dir + "/blurred.bmp", [=](const Picture &p) { CHECK(light(p) > *sharp * 0.6f); });
}

// The reflections read the picture before: what the option gives back is still there when they do
TEST_CASE(focus_turned_off_under_the_reflections) {
  const std::string dir = testing::tempDir("focus_reflections");
  steps.step(3, [&engine] {
    darkView(engine);
    nearAndFar(engine);
    engine.create("Floor", Desc("box").at(0, -2, -10).size(40, 0.1f, 40));
    engine.getComponentManager().addInPlace<Skybox>(engine.create("Sky").id()).ssrEnabled = true;
    engine.graphics().setSsr(true);
    engine.graphics().setTaa(false);
    engine.camera().setFocus(4.0f, 1.0f);
  });
  steps.step(5, [&engine] {
    CHECK(renderer(engine).depthOfField().holdsTextures());
    engine.graphics().setDepthOfField(false);
    CHECK(renderer(engine).depthOfField().holdsTextures());
  });
  look(engine, steps, dir + "/off.bmp", [](const Picture &p) { CHECK(p.at(0.3f, 0.5f).g > 100.0f); });
}

// At a smaller render size, with MSAA, upscaled in time and after the window changed, the same things are blurred
TEST_CASE(focus_at_any_size_and_antialiasing) {
  const std::string dir = testing::tempDir("focus_sizes");
  const std::vector<std::function<void()>> settings = {
      [&engine] { engine.graphics().setMsaa(4); },
      [&engine] { engine.graphics().setRenderScale(0.6f); },
      [&engine] { engine.graphics().setTaa(true); },
      [&engine] {
        engine.setWindowSize(641, 359); // odd: half of it is not exact
        engine.graphics().setMsaa(0);
      },
      [&engine] {
        engine.graphics().setTaa(false);
        engine.graphics().setRenderScale(1.0f);
      },
  };
  steps.step(3, [&engine] {
    darkView(engine);
    nearAndFar(engine);
    engine.get<Model>(engine.find("Near").id()).opacity = 0.8f; // with the depth of what is see-through too
    engine.camera().setFocus(80.0f, 1.0f);
  });
  for (size_t i = 0; i < settings.size(); ++i) {
    steps.step(1, settings[i]);
    steps.step(12, [] {});
    look(engine, steps, dir + "/" + std::to_string(i) + ".bmp", [](const Picture &p) {
      const float half = static_cast<float>(p.height) / 720.0f; // the blur is a share of it
      CHECK(static_cast<float>(edge(p, 0.30f, 0.48f, p.at(0.3f, 0.5f).g)) >= std::max(kBlurred * half, 6.0f));
      CHECK(farEdge(p) <= kSharp + 2);
      CHECK(p.at(0.7f, 0.5f).g > 195.0f);
    });
  }
}

TEST_CASE(focus_is_the_players_to_turn_off) {
  const std::string dir = testing::tempDir("focus_option");
  steps.step(3, [&engine] {
    darkView(engine);
    nearAndFar(engine);
    CHECK(engine.graphics().depthOfField());
    engine.camera().setFocus(4.0f, 1.0f);
  });
  look(engine, steps, dir + "/on.bmp", [&engine](const Picture &p) {
    CHECK(farEdge(p) >= kBlurred);
    CHECK(renderer(engine).depthOfField().holdsTextures());
    CHECK(engine.settings().set("depthOfField", false));
    CHECK(!engine.graphics().depthOfField());
  });
  look(engine, steps, dir + "/off.bmp", [&engine](const Picture &p) {
    CHECK(farEdge(p) <= kSharp);
    CHECK_NEAR(engine.camera().focus().blur, 1.0f, 1e-6f); // what the game asked for stays
  });
  steps.step(320, [&engine] { CHECK(!renderer(engine).depthOfField().holdsTextures()); }); // let go in the end
  steps.step(0, [&engine] { engine.graphics().setDepthOfField(true); });
  look(engine, steps, dir + "/again.bmp", [](const Picture &p) { CHECK(farEdge(p) >= kBlurred); });
}

TEST_CASE(focus_comes_in_over_time_and_goes_on_when_asked_again) {
  steps.step(2, [&engine] {
    darkView(engine);
    engine.time().setScale(0.05f); // it is in real time
    engine.camera().setFocus(6.0f, 1.0f, 1.0f);
    CHECK_NEAR(engine.camera().focus().blur, 0.0f, 1e-6f);
    CHECK_NEAR(engine.camera().focus().distance, 6.0f, 1e-6f); // nothing is sharp to go from
  });
  for (int i = 0; i < 30; ++i) // as a script does every frame
    steps.step(1, [&engine] { engine.camera().setFocus(6.0f, 1.0f, 1.0f); });
  auto paused = std::make_shared<float>(0.0f);
  steps.step(0, [&engine, paused] {
    *paused = engine.camera().focus().blur;
    CHECK(*paused > 0.4f && *paused < 0.6f);
    engine.time().setPaused(true);
  });
  steps.step(30, [&engine, paused] {
    CHECK_NEAR(engine.camera().focus().blur, *paused, 0.02f);
    engine.time().setPaused(false);
  });
  steps.step(40, [&engine] {
    CHECK_NEAR(engine.camera().focus().blur, 1.0f, 1e-6f);
    engine.camera().setFocus(12.0f, 1.0f, 1.0f); // another: from what is seen
  });
  steps.step(30, [&engine] {
    CHECK_NEAR(engine.camera().focus().distance, 9.0f, 0.4f);
    engine.camera().setFocus(2.0f, 0.5f); // at once
    CHECK((engine.camera().focus() == CameraFocus{2.0f, 0.5f}));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    engine.camera().setFocus(nan, nan, nan);
    CHECK((engine.camera().focus() == CameraFocus{10.0f, 0.0f}));
  });
}

TEST_CASE(focus_follows_an_entity) {
  auto boss = std::make_shared<GameEntity>();
  steps.step(2, [&engine, boss] {
    darkView(engine);
    GameEntity none;
    engine.camera().setFocus(none, 1.0f);
    CHECK_NEAR(engine.camera().focus().blur, 0.0f, 1e-6f);
    // Without a model it is where it stands; with one, the middle of it. How far to the side does not count
    *boss = engine.create("Boss", Desc("").at(3, 0, -8));
    engine.camera().setFocus(*boss, 0.7f);
    CHECK_NEAR(engine.camera().focus().distance, 8.0f, 1e-3f);
  });
  steps.step(1, [boss] { boss->setPosition(glm::vec3(0, 0, -20)); });
  steps.step(2, [&engine, boss] {
    CHECK_NEAR(engine.camera().focus().distance, 20.0f, 1e-3f);
    engine.camera().lookAt(glm::vec3(0, 0, -5), glm::vec3(0, 0, -20));
  });
  steps.step(2, [&engine, boss] {
    CHECK_NEAR(engine.camera().focus().distance, 15.0f, 1e-3f);
    boss->setPosition(glm::vec3(0, 0, 30)); // behind the camera
  });
  steps.step(2, [&engine, boss] {
    CHECK_NEAR(engine.camera().focus().distance, 0.01f, 1e-3f);
    boss->setPosition(glm::vec3(0, 0, -12));
  });
  steps.step(2, [&engine, boss] {
    CHECK_NEAR(engine.camera().focus().distance, 7.0f, 1e-3f);
    boss->destroy();
  });
  steps.step(5, [&engine] { // gone: it stays where it was
    CHECK_NEAR(engine.camera().focus().distance, 7.0f, 1e-3f);
    CHECK_NEAR(engine.camera().focus().blur, 0.7f, 1e-6f);
  });
}

// What a script asked for ends with the scene and with Stop, and the camera has its own again
TEST_CASE(focus_ends_with_the_scene_and_with_stop) {
  const std::string path = testing::tempDir("focus_scene") + "/a.json";
  CHECK(JsonFile::writeText(path, R"({"format":"keep-scene","version":3,"entities":[{"name":"Camera","components":
      {"Transform":{},"Camera":{"active":true,"focus":{"distance":3,"blur":0.25}}}}]})"));
  const CameraFocus own{3.0f, 0.25f};
  engine.loadScene(path);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  steps.step(2, [&engine, own] {
    CHECK((engine.camera().focus() == own));
    engine.editing().play();
  });
  steps.step(2, [&engine] { engine.camera().setFocus(9.0f, 1.0f, 0.2f); });
  steps.step(20, [&engine] {
    CHECK((engine.camera().focus() == CameraFocus{9.0f, 1.0f}));
    engine.editing().stop(); // the test host resumes at once
  });
  steps.step(3, [&engine, own] {
    CHECK((engine.camera().focus() == own));
    engine.camera().setFocus(9.0f, 1.0f, 2.0f);
  });
  steps.step(2, [&engine, path] { engine.loadScene(path); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene again", 300);
  steps.step(30, [&engine, own] { CHECK((engine.camera().focus() == own)); });
}

// Once it is there, who else changes the camera's focus has the say: the editor, a script by the component
TEST_CASE(focus_is_not_written_again_once_there) {
  const auto own = [&engine]() -> CameraFocus & { return engine.get<Camera>(engine.find("TestCamera").id()).focus; };
  steps.step(2, [&engine] {
    darkView(engine);
    engine.camera().setFocus(6.0f, 1.0f, 0.1f);
  });
  steps.step(20, [own] {
    CHECK((own() == CameraFocus{6.0f, 1.0f}));
    own() = {3.0f, 0.5f};
  });
  steps.step(5, [&engine, own] {
    CHECK((own() == CameraFocus{3.0f, 0.5f}));
    engine.camera().setFocus(6.0f, 1.0f, 0.1f); // asked for again, it is not there
  });
  steps.step(20, [&engine, own] {
    CHECK((own() == CameraFocus{6.0f, 1.0f}));
    engine.camera().setFocus(engine.create("Boss", Desc("").at(0, 0, -7)), 0.4f);
    own() = {3.0f, 0.5f};
  });
  steps.step(2, [own] { CHECK((own() == CameraFocus{7.0f, 0.4f})); }); // what follows goes on
}

// What was asked for before Play is the camera's own by then: Stop does not take back what was edited since
TEST_CASE(focus_edited_after_a_request_survives_play) {
  const std::string path = testing::tempDir("focus_play") + "/a.json";
  CHECK(JsonFile::writeText(path, R"({"format":"keep-scene","version":3,"entities":[{"name":"Camera","components":
      {"Transform":{},"Camera":{"active":true,"focus":{"distance":3,"blur":0.25}}}}]})"));
  const auto own = [&engine]() -> CameraFocus & { return engine.get<Camera>(engine.find("Camera").id()).focus; };
  engine.loadScene(path);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  steps.step(2, [&engine] { engine.camera().setFocus(6.0f, 1.0f); });
  steps.step(2, [&engine, own] {
    own() = {4.0f, 0.5f};
    engine.editing().play();
  });
  steps.step(3, [&engine, own] {
    CHECK((own() == CameraFocus{4.0f, 0.5f}));
    engine.camera().setFocus(9.0f, 1.0f);
  });
  steps.step(3, [&engine] { engine.editing().stop(); });
  steps.step(3, [own] { CHECK((own() == CameraFocus{4.0f, 0.5f})); });
}

// Play from a game that has asked for a focus: it goes on, and Stop has the scene's own, however far it had come. What
// is written to the camera during Play is not kept either.
TEST_CASE(focus_asked_for_before_play_is_not_the_scenes) {
  const std::string path = testing::tempDir("focus_before_play") + "/a.json";
  CHECK(JsonFile::writeText(path, R"({"format":"keep-scene","version":3,"entities":[{"name":"Camera","components":
      {"Transform":{},"Camera":{"active":true,"focus":{"distance":3,"blur":0.25}}}}]})"));
  const auto own = [&engine]() -> CameraFocus & { return engine.get<Camera>(engine.find("Camera").id()).focus; };
  engine.loadScene(path);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  steps.step(2, [&engine] { engine.camera().setFocus(6.0f, 1.0f, 0.5f); });
  steps.step(10, [&engine, own] {
    CHECK(own().blur > 0.3f && own().blur < 0.9f);
    engine.editing().play();
  });
  steps.step(40, [&engine, own] {
    CHECK((own() == CameraFocus{6.0f, 1.0f}));
    engine.editing().stop();
  });
  steps.step(3, [&engine, own] {
    CHECK((own() == CameraFocus{3.0f, 0.25f}));
    engine.editing().play();
  });
  steps.step(3, [&engine, own] {
    own() = {20.0f, 0.75f};
    engine.camera().setFocus(9.0f, 1.0f);
  });
  steps.step(3, [&engine] { engine.editing().stop(); });
  steps.step(3, [own] { CHECK((own() == CameraFocus{3.0f, 0.25f})); });
}

// A request is for the camera that was active: it is there when that one is looked through again
TEST_CASE(focus_stays_with_its_camera) {
  auto other = std::make_shared<GameEntity>();
  const auto use = [&engine](Entity camera) {
    engine.getSystemManager().getSystem<CameraSystem>().setActiveCamera(camera);
  };
  steps.step(2, [&engine, other, use] {
    darkView(engine);
    *other = engine.create("Other");
    engine.getComponentManager().addInPlace<Camera>(other->id()).focus = {2.0f, 0.25f};
    engine.camera().setFocus(6.0f, 1.0f, 0.2f);
    use(other->id());
  });
  steps.step(30, [&engine, other] {
    CHECK((engine.camera().focus() == CameraFocus{2.0f, 0.25f}));
    CHECK((engine.get<Camera>(engine.find("TestCamera").id()).focus == CameraFocus{6.0f, 1.0f}));
    engine.camera().setFocus(9.0f, 0.5f); // of this one: the first has its own again
    CHECK((engine.camera().focus() == CameraFocus{9.0f, 0.5f}));
    CHECK_NEAR(engine.get<Camera>(engine.find("TestCamera").id()).focus.blur, 0.0f, 1e-6f);
    other->destroy();
  });
  steps.step(3, [&engine, use] {
    use(engine.find("TestCamera").id());
    engine.camera().setFocus(5.0f, 0.5f);
    CHECK((engine.camera().focus() == CameraFocus{5.0f, 0.5f}));
  });
}

// Where the editor flies by itself all is sharp
TEST_CASE(focus_is_not_in_the_editors_own_view) {
  Engine *game = &engine;
  const auto frozen = testing::FrozenSteps::make();
  const auto seen = [game] {
    const Camera *view = game->getSystemManager().getSystem<CameraSystem>().viewCamera();
    CHECK(view != nullptr);
    return view ? view->focus : CameraFocus();
  };
  frozen->step([=] { // through the game's camera until it flies
    CHECK_NEAR(seen().blur, 1.0f, 1e-6f);
    game->getSystemManager().getSystem<CameraSystem>().movableView()->position.x += 1.0f;
  });
  frozen->step([=] {
    CHECK_NEAR(seen().blur, 0.0f, 1e-6f);
    CHECK_NEAR(game->activeCamera()->focus.blur, 1.0f, 1e-6f); // as the game has it
    game->editing().resume();
  });
  steps.step(3, [game, seen, frozen] {
    darkView(*game);
    game->camera().setFocus(4.0f, 1.0f);
    CHECK_NEAR(seen().blur, 1.0f, 1e-6f);
    game->getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, true);
    game->editing().pause();
    testing::FrozenSteps::start(frozen);
  });
  steps.until([frozen] { return frozen->done(); }, "the frozen steps", 600);
  steps.step(3, [seen] { CHECK_NEAR(seen().blur, 1.0f, 1e-6f); });
}
