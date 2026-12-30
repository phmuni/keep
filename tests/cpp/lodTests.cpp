// Levels of detail: the simplified versions a mesh gets when it loads (they exist, shrink, keep their parts and their
// borders, and come back from the mesh cache), which one a model is drawn at (by distance, with the bias and the
// per-model switch, the same in the sun's shadow pass, without cracks between parts, skinned models still posed), and
// what scenes and the settings keep.

#include "components/animator.h"
#include "components/camera.h"
#include "components/light.h"
#include "components/model.h"
#include "describe.h"
#include "engine/engine.h"
#include "engine/playerSettings.h"
#include "picture.h"
#include "rendering/lodColors.h"
#include "rendering/resources/mesh.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/cameraSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <tuple>
#include <vector>

namespace {
const std::string kKnight = "models/knight/knight.glb";
const std::string kSphere = "models/sphere/sphere.obj"; // 3968 triangles

RenderSystem &renderOf(Engine &engine) { return engine.getSystemManager().getSystem<RenderSystem>(); }
const Mesh &meshOf(Engine &engine, Entity entity) {
  return engine.getSystemManager().getSystem<ResourceSystem>().getMesh(engine.get<Model>(entity).meshHandle);
}
// The last frame drawn: the steps run before the next one starts
const RenderStats &statsOf(Engine &engine) { return renderOf(engine).getRenderer().getLastFrameStats(); }

// What the first frame of a test sees: just the test camera, at the origin looking down -Z
void setUpCamera(Engine &engine, float fov = 60.0f) {
  engine.setWindowSize(640, 360);
  Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
  camera.lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
  camera.fov = fov;
}

// How far (to the middle of a model of this mesh and scale) it is when its level's error shows as `pixels` on the
// screen, worked out from the same numbers the renderer uses
float distanceForPixels(Engine &engine, Entity entity, int level, float pixels) {
  const Mesh &mesh = meshOf(engine, entity);
  Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
  auto &cameras = engine.getSystemManager().getSystem<CameraSystem>();
  const float pixelsPerUnit = 0.5f * static_cast<float>(renderOf(engine).getRenderer().renderSize().y) *
                              cameras.getProjectionMatrix(camera)[1][1];
  const float scale = engine.get<Transform>(entity).scale.x;
  return mesh.lodError(level) * scale * pixelsPerUnit / pixels + mesh.getBoundsRadius() * scale;
}

void placeAt(Engine &engine, GameEntity entity, float distance) {
  engine.get<Transform>(entity.id()).position = glm::vec3(0.0f, 0.0f, -distance);
}

// The picture of a scene and where its model is: whether each pixel is the model (not the background)
struct Mask {
  int width = 0, height = 0;
  std::vector<uint8_t> inside; // 1 where the pixel differs from the corner's color
  int count() const { return static_cast<int>(std::count(inside.begin(), inside.end(), uint8_t(1))); }
};

Mask readMask(const std::string &bmpPath) {
  Mask mask;
  SDL_Surface *loaded = SDL_LoadBMP(bmpPath.c_str());
  if (!loaded) {
    testing::context().fail("cannot read the screenshot " + bmpPath);
    return mask;
  }
  SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (!rgba)
    return mask;
  mask.width = rgba->w;
  mask.height = rgba->h;
  auto pixelAt = [&](int x, int y) { return static_cast<const uint8_t *>(rgba->pixels) + y * rgba->pitch + x * 4; };
  const uint8_t *corner = pixelAt(0, 0);
  for (int y = 0; y < rgba->h; ++y)
    for (int x = 0; x < rgba->w; ++x) {
      const uint8_t *p = pixelAt(x, y);
      const int delta =
          std::abs(int(p[0]) - corner[0]) + std::abs(int(p[1]) - corner[1]) + std::abs(int(p[2]) - corner[2]);
      mask.inside.push_back(delta > 24 ? 1 : 0);
    }
  SDL_DestroySurface(rgba);
  return mask;
}

// Background pixels with the model to their left and right on the same row: the holes of the silhouette, where a crack
// between parts would show (the gaps between a knight's legs are in both pictures)
int holes(const Mask &mask) {
  int total = 0;
  for (int y = 0; y < mask.height; ++y) {
    int first = -1, last = -1;
    for (int x = 0; x < mask.width; ++x)
      if (mask.inside[static_cast<size_t>(y) * mask.width + x]) {
        if (first < 0)
          first = x;
        last = x;
      }
    for (int x = first + 1; first >= 0 && x < last; ++x)
      if (!mask.inside[static_cast<size_t>(y) * mask.width + x])
        ++total;
  }
  return total;
}

// Overlap of two silhouettes: pixels in both over pixels in either
float overlap(const Mask &a, const Mask &b) {
  int both = 0, either = 0;
  for (size_t i = 0; i < a.inside.size() && i < b.inside.size(); ++i) {
    both += a.inside[i] && b.inside[i];
    either += a.inside[i] || b.inside[i];
  }
  return either ? static_cast<float>(both) / either : 0.0f;
}

void shootMask(testing::Steps &steps, Engine &engine, const std::string &path, const std::shared_ptr<Mask> &mask) {
  steps.step(3, [&engine, path]() { engine.captureScreenshot(path, 0.0f, false); });
  steps.step(2, [path, mask]() { *mask = readMask(path); });
}

// A scene with just the models: no sun, no ambient occlusion, no shadows, so the one lit pass is what the counts show
void plainScene(Engine &engine) {
  setUpCamera(engine);
  engine.graphics().setSsao(false);
  engine.graphics().setSsr(false);
  engine.setToggle(Toggle::Shadows, false);
}
} // namespace

TEST_CASE(lod_levels_exist_shrink_and_keep_their_parts) {
  const MeshData knight = Mesh::parse(EngineConfig::resolveAsset(kKnight));
  CHECK(knight.loaded);
  CHECK(knight.lods.size() >= 2);
  const uint32_t base = knight.lods.empty() ? 0 : knight.lods.front().range.start;
  CHECK_EQ(knight.indices.size(), size_t(knight.lods.back().range.start + knight.lods.back().range.count));
  CHECK(base > 0);

  // Level 0 is what it always was: the submeshes cover exactly the first `base` indices
  uint32_t covered = 0;
  for (const Submesh &part : knight.submeshes) {
    covered += part.indexCount;
    CHECK(part.indexStart + part.indexCount <= base);
  }
  CHECK_EQ(covered, base);

  uint32_t previousTriangles = base / 3;
  float previousError = 0.0f;
  uint32_t nextStart = base;
  for (const MeshLod &lod : knight.lods) {
    CHECK(lod.triangles < previousTriangles);          // each level has fewer triangles...
    CHECK(lod.triangles <= previousTriangles * 3 / 4); // ...by a worthwhile share
    CHECK(lod.error > previousError);                  // ...and strays further
    CHECK_EQ(lod.range.start, nextStart);              // the levels follow one another
    CHECK_EQ(lod.range.count, lod.triangles * 3);
    CHECK_EQ(lod.parts.size(), knight.submeshes.size());
    uint32_t sum = 0;
    for (size_t i = 0; i < lod.parts.size(); ++i) {
      sum += lod.parts[i].count;
      CHECK(lod.parts[i].start >= lod.range.start &&
            lod.parts[i].start + lod.parts[i].count <= lod.range.start + lod.range.count);
      CHECK(lod.parts[i].count <= knight.submeshes[i].indexCount); // a part only loses triangles
      // Its triangles use only vertices the part itself had, so its material and shader still fit it
      std::set<uint32_t> own(knight.indices.begin() + knight.submeshes[i].indexStart,
                             knight.indices.begin() + knight.submeshes[i].indexStart + knight.submeshes[i].indexCount);
      for (uint32_t k = 0; k < lod.parts[i].count; ++k)
        if (!own.count(knight.indices[lod.parts[i].start + k])) {
          CHECK(false);
          break;
        }
    }
    CHECK_EQ(sum, lod.range.count);
    previousTriangles = lod.triangles;
    previousError = lod.error;
    nextStart = lod.range.start + lod.range.count;
  }

  // The parts of a level are laid out in the order of the parts of level 0, so ranges of one material still merge
  std::vector<uint32_t> order(knight.submeshes.size());
  for (uint32_t i = 0; i < order.size(); ++i)
    order[i] = i;
  std::sort(order.begin(), order.end(),
            [&](uint32_t a, uint32_t b) { return knight.submeshes[a].indexStart < knight.submeshes[b].indexStart; });
  for (const MeshLod &lod : knight.lods)
    for (size_t i = 1; i < order.size(); ++i)
      CHECK_EQ(lod.parts[order[i]].start, lod.parts[order[i - 1]].start + lod.parts[order[i - 1]].count);

  // Only the original triangles are geometry to hit (picking, physics, navigation)
  CHECK(knight.collisionIndices.size() <= base);
}

TEST_CASE(lod_small_meshes_get_none_and_big_ones_get_some) {
  CHECK(Mesh::parse(EngineConfig::resolveAsset("models/box/box.obj")).lods.empty());
  CHECK(Mesh::parse(EngineConfig::resolveAsset("models/tentacle/tentacle.glb")).lods.empty()); // 342 triangles
  const MeshData sphere = Mesh::parse(EngineConfig::resolveAsset(kSphere));
  CHECK(sphere.lods.size() >= 3 && int(sphere.lods.size()) <= Mesh::kMaxLodLevels);
}

// A finely modeled wall with a gentle relief, like a scanned one, and a small rough part that cannot lose much without
// showing it. The wall's half goes with next to no change, so the whole is drawn lighter from close by: the rough part,
// kept as it is for those levels, does not hold it back.
TEST_CASE(lod_a_dense_part_gets_lighter_near_beside_a_rough_one) {
  const std::string file = testing::tempDir("lod_dense") + "/wall.obj";
  constexpr int fine = 160, rough = 24;
  {
    std::ofstream out(file);
    int first = 1;
    const auto sheet = [&](const char *name, int n, float size, float left, float relief, float wave) {
      out << "o " << name << "\n";
      for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x)
          out << "v " << left + size * x / n << ' ' << size * y / n << ' '
              << relief * std::sin(x * wave) * std::cos(y * wave) << '\n';
      out << "usemtl " << name << "\n";
      for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
          const int a = first + y * (n + 1) + x, b = a + n + 1;
          out << "f " << a << ' ' << a + 1 << ' ' << b + 1 << "\nf " << a << ' ' << b + 1 << ' ' << b << '\n';
        }
      first += (n + 1) * (n + 1);
    };
    sheet("Wall", fine, 8.0f, 0.0f, 0.05f, 0.12f);
    sheet("Rough", rough, 1.0f, 9.0f, 0.2f, 1.3f);
  }
  const MeshData wall = Mesh::parse(file);
  CHECK_EQ(int(wall.submeshes.size()), 2);
  const float diagonal = std::sqrt(10.0f * 10.0f + 8.0f * 8.0f);
  bool halved = false;
  for (const MeshLod &lod : wall.lods)
    halved |= lod.triangles <= fine * fine * 11 / 10 && lod.error < 0.001f * diagonal;
  CHECK(halved);
}

// A bumpy sheet of 64 x 64 squares in two parts that meet along x = 0: the seam is an open edge of each, so a level
// must leave it where it is in both, or a crack opens between the parts
TEST_CASE(lod_parts_that_touch_keep_the_same_seam_vertices) {
  const std::string file = testing::tempDir("lod_seam") + "/sheet.obj";
  {
    std::ofstream out(file);
    constexpr int n = 64;
    for (int z = 0; z <= n; ++z)
      for (int x = 0; x <= n; ++x)
        out << "v " << (x - n / 2) * 0.1f << " " << 0.15f * std::sin(x * 0.4f) * std::cos(z * 0.3f) << " "
            << (z - n / 2) * 0.1f << "\n";
    auto index = [&](int x, int z) { return z * (n + 1) + x + 1; };
    for (int part = 0; part < 2; ++part) {
      out << "o " << (part ? "Right" : "Left") << "\n";
      for (int z = 0; z < n; ++z)
        for (int x = part * n / 2; x < (part + 1) * n / 2; ++x) {
          out << "f " << index(x, z) << " " << index(x, z + 1) << " " << index(x + 1, z + 1) << "\n";
          out << "f " << index(x, z) << " " << index(x + 1, z + 1) << " " << index(x + 1, z) << "\n";
        }
    }
  }
  const MeshData sheet = Mesh::parse(file);
  CHECK(sheet.loaded);
  CHECK_EQ(int(sheet.submeshes.size()), 2);
  CHECK(sheet.lods.size() >= 2);
  // The seam's vertices (by position) that each part's triangles use, per level
  auto seam = [&](IndexRange range) {
    std::set<std::tuple<float, float>> positions;
    for (uint32_t i = 0; i < range.count; ++i) {
      const glm::vec3 &p = sheet.vertices[sheet.indices[range.start + i]].position;
      if (std::abs(p.x) < 1e-5f)
        positions.insert({p.y, p.z});
    }
    return positions;
  };
  const auto left0 = seam({sheet.submeshes[0].indexStart, sheet.submeshes[0].indexCount});
  CHECK_EQ(int(left0.size()), 65);
  for (const MeshLod &lod : sheet.lods) {
    CHECK(lod.parts[0].count < sheet.submeshes[0].indexCount); // the interior did get simpler
    const auto left = seam(lod.parts[0]), right = seam(lod.parts[1]);
    CHECK(left == left0);
    CHECK(right == left0);
  }
}

TEST_CASE(lod_the_mesh_cache_keeps_the_levels) {
  // The sphere's OBJ is cached the first time it is read; whatever the order the tests ran in, the second read is
  // from the cache and has the same levels
  const MeshData first = Mesh::parse(EngineConfig::resolveAsset(kSphere));
  const MeshData second = Mesh::parse(EngineConfig::resolveAsset(kSphere));
  CHECK(second.fromCache);
  CHECK(!second.lods.empty());
  CHECK_EQ(second.lods.size(), first.lods.size());
  CHECK_EQ(second.indices.size(), first.indices.size());
  CHECK(second.indices == first.indices);
  for (size_t i = 0; i < first.lods.size() && i < second.lods.size(); ++i) {
    CHECK_EQ(second.lods[i].triangles, first.lods[i].triangles);
    CHECK_EQ(second.lods[i].error, first.lods[i].error);
    CHECK_EQ(second.lods[i].range.start, first.lods[i].range.start);
    CHECK_EQ(second.lods[i].range.count, first.lods[i].range.count);
    CHECK_EQ(second.lods[i].parts.size(), first.lods[i].parts.size());
  }
}

TEST_CASE(lod_a_near_model_draws_full_detail_and_a_far_one_a_coarser_level) {
  auto sphere = std::make_shared<GameEntity>();
  steps.step(0, [&engine, sphere]() {
    plainScene(engine);
    *sphere = engine.create("Sphere", Desc(kSphere).at(0, 0, -3));
  });
  steps.step(3, [&engine, sphere]() {
    const Mesh &mesh = meshOf(engine, sphere->id());
    CHECK(mesh.lodCount() >= 4);
    CHECK_EQ(engine.get<Model>(sphere->id()).lodLevel, 0);
    CHECK_EQ(statsOf(engine).triangles, int(mesh.lodTriangles(0)));
    placeAt(engine, *sphere, 60.0f);
  });
  steps.step(3, [&engine, sphere]() {
    const Mesh &mesh = meshOf(engine, sphere->id());
    const int level = engine.get<Model>(sphere->id()).lodLevel;
    CHECK_EQ(level, mesh.lodCount() - 1);
    CHECK_EQ(statsOf(engine).triangles, int(mesh.lodTriangles(level)));
    CHECK(statsOf(engine).triangles < int(mesh.lodTriangles(0)) / 4);
    // Opting out puts it back at full detail
    engine.get<Model>(sphere->id()).lod = false;
  });
  steps.step(3, [&engine, sphere]() {
    CHECK_EQ(engine.get<Model>(sphere->id()).lodLevel, 0);
    CHECK_EQ(statsOf(engine).triangles, int(meshOf(engine, sphere->id()).lodTriangles(0)));
  });
}

// The editor's view of them: each model in its level's color, the same picture as before once it is off
TEST_CASE(lod_view_colors_each_model_by_its_level) {
  const std::string dir = testing::tempDir("lod_view");
  auto spheres = std::make_shared<std::vector<GameEntity>>();
  steps.step(0, [&engine, spheres]() {
    plainScene(engine);
    engine.graphics().setSkyColor(glm::vec3(0.0f));
    engine.graphics().setAmbient(glm::vec3(1.0f), 0.5f);
    engine.setToggle(Toggle::Bloom, false);
    spheres->push_back(engine.create("Near", Desc(kSphere).at(-1.5f, 0, -4)));
    spheres->push_back(engine.create("Far", Desc(kSphere).at(0, 0, -60).size(8)));
    spheres->push_back(engine.create("Glass", Desc(kSphere).at(1.5f, 0.8f, -4).size(0.5f)));
    engine.get<Model>(spheres->back().id()).opacity = 0.7f;
    for (const GameEntity &sphere : *spheres)
      engine.get<Model>(sphere.id()).impostor = ImpostorMode::No;
    engine.get<Model>(spheres->front().id()).lod = false; // whole: the white one
    engine.create("Box", Desc("box").at(1.5f, -0.8f, -4).size(0.5f));
    GameEntity picture = engine.create("Picture", Desc(kSphere).at(0, 20, -60).size(8));
    engine.get<Model>(picture.id()).impostor = ImpostorMode::Yes;
  });
  steps.step(90, [&engine, dir]() { engine.captureScreenshot(dir + "/before.bmp"); });
  steps.step(2, [&engine]() { engine.editing().setLodView(true); });
  steps.step(3, [&engine, dir]() { engine.captureScreenshot(dir + "/levels.bmp"); });
  steps.step(2, [&engine]() { engine.editing().setLodView(false); });
  steps.step(3, [&engine, dir]() { engine.captureScreenshot(dir + "/after.bmp"); });
  steps.step(2, [&engine, spheres, dir]() {
    const Picture before = readPicture(dir + "/before.bmp"), levels = readPicture(dir + "/levels.bmp"),
                  after = readPicture(dir + "/after.bmp");
    CHECK(after.pixels == before.pixels);
    Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
    auto &cameras = engine.getSystemManager().getSystem<CameraSystem>();
    const glm::mat4 toClip = cameras.getProjectionMatrix(camera) * cameras.getViewMatrix(camera);
    // The hue there is the color's: the nearest to it of all of them, whatever the light
    const auto seenAt = [&](const char *name) {
      const glm::vec4 clip = toClip * glm::vec4(engine.get<Transform>(engine.find(name).id()).position, 1.0f);
      return levels.at(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
    };
    const auto shows = [&](const char *name, const glm::vec3 &wanted) {
      const glm::vec3 seen = seenAt(name);
      const auto apart = [&](const glm::vec3 &color) {
        return glm::distance(glm::normalize(seen + 1e-3f), glm::normalize(color));
      };
      std::vector<glm::vec3> others(std::begin(lodColors::kLevels), std::end(lodColors::kLevels));
      others.push_back(lodColors::kImpostor);
      for (const glm::vec3 &other : others)
        if (apart(other) < apart(wanted) - 1e-3f) {
          testing::context().fail(std::string(name) + " is drawn " + std::to_string(seen.x) + " " +
                                  std::to_string(seen.y) + " " + std::to_string(seen.z));
          return;
        }
    };
    const auto colorOf = [&](size_t i) {
      const Entity id = (*spheres)[i].id();
      return lodColors::of(engine.get<Model>(id).lodLevel, meshOf(engine, id).lodCount());
    };
    const int farLevel = engine.get<Model>((*spheres)[1].id()).lodLevel;
    CHECK(farLevel > engine.get<Model>((*spheres)[0].id()).lodLevel);
    shows("Near", colorOf(0));
    shows("Far", colorOf(1));
    shows("Glass", colorOf(2));
    shows("Box", lodColors::kNoLevels);
    CHECK(seenAt("Box").y < 0.7f * seenAt("Near").y); // gray, not the white of full detail
    CHECK(lodColors::of(0, 1) == lodColors::kNoLevels);
    CHECK_EQ(renderOf(engine).impostorCount(), 1);
    shows("Picture", lodColors::kImpostor);
  });
}

TEST_CASE(lod_each_level_is_chosen_where_its_error_is_under_a_pixel) {
  auto sphere = std::make_shared<GameEntity>();
  steps.step(0, [&engine, sphere]() {
    plainScene(engine);
    *sphere = engine.create("Sphere", Desc(kSphere).at(0, 0, -3));
  });
  // Level L is chosen in the stretch where level L's error is under a pixel and level L + 1's is not
  for (int level = 0; level < 3; ++level) {
    steps.step(2, [&engine, sphere, level]() {
      const float distance = distanceForPixels(engine, sphere->id(), level + 1, 1.05f);
      placeAt(engine, *sphere, distance);
      engine.get<Model>(sphere->id()).lodLevel = 0;
    });
    steps.step(2, [&engine, sphere, level]() {
      // Level + 1 shows as a little over a pixel here, so it is too coarse; level is finer (smaller error) and fits
      CHECK_EQ(engine.get<Model>(sphere->id()).lodLevel, level);
    });
  }
  // A bias of 2 doubles the pixel: the level whose error shows as 1.5 pixels is fine then
  steps.step(0, [&engine, sphere]() {
    engine.graphics().setLodBias(2.0f);
    CHECK_NEAR(engine.graphics().lodBias(), 2.0f, 1e-6f);
    placeAt(engine, *sphere, distanceForPixels(engine, sphere->id(), 1, 1.5f));
    engine.get<Model>(sphere->id()).lodLevel = 0;
  });
  steps.step(2, [&engine, sphere]() { CHECK(engine.get<Model>(sphere->id()).lodLevel >= 1); });
  steps.step(0, [&engine, sphere]() {
    engine.graphics().setLodBias(0.0f); // off
    engine.get<Model>(sphere->id()).lodLevel = 3;
  });
  steps.step(2, [&engine, sphere]() { CHECK_EQ(engine.get<Model>(sphere->id()).lodLevel, 0); });
  steps.step(0, [&engine]() {
    engine.graphics().setLodBias(99.0f);
    CHECK_NEAR(engine.graphics().lodBias(), RenderSystem::kMaxLodBias, 1e-6f); // clamped
    engine.graphics().setLodBias(-1.0f);
    CHECK_NEAR(engine.graphics().lodBias(), 0.0f, 1e-6f);
  });
}

TEST_CASE(lod_a_model_at_a_boundary_does_not_flicker) {
  auto near = std::make_shared<GameEntity>(), far = std::make_shared<GameEntity>();
  steps.step(0, [&engine, near, far]() {
    plainScene(engine);
    *near = engine.create("Near", Desc(kSphere).at(-1, 0, -3));
    *far = engine.create("Far", Desc(kSphere).at(1, 0, -3));
  });
  // 0.9 pixels of level 1's error: just under the pixel, but not under 0.8 of it. The one that came from full detail
  // stays at full detail, the one that came from far away stays at level 1.
  steps.step(2, [&engine, near, far]() {
    placeAt(engine, *near, distanceForPixels(engine, near->id(), 1, 2.0f));
    engine.get<Transform>(near->id()).position.x = -1.0f;
    placeAt(engine, *far, 60.0f);
    engine.get<Transform>(far->id()).position.x = 1.0f;
  });
  steps.step(2, [&engine, near, far]() {
    const float distance = distanceForPixels(engine, near->id(), 1, 0.9f);
    placeAt(engine, *near, distance);
    placeAt(engine, *far, distance);
    engine.get<Transform>(near->id()).position.x = -1.0f;
    engine.get<Transform>(far->id()).position.x = 1.0f;
    CHECK_EQ(engine.get<Model>(near->id()).lodLevel, 0);
    CHECK_EQ(engine.get<Model>(far->id()).lodLevel, meshOf(engine, far->id()).lodCount() - 1);
  });
  steps.step(3, [&engine, near, far]() {
    CHECK_EQ(engine.get<Model>(near->id()).lodLevel, 0);
    CHECK_EQ(engine.get<Model>(far->id()).lodLevel, 1);
  });
  steps.step(5, [&engine, near, far]() {
    CHECK_EQ(engine.get<Model>(near->id()).lodLevel, 0);
    CHECK_EQ(engine.get<Model>(far->id()).lodLevel, 1);
  });
}

TEST_CASE(lod_entities_at_one_level_share_a_draw_and_levels_make_draws) {
  auto spheres = std::make_shared<std::vector<GameEntity>>();
  auto baseline = std::make_shared<int>(0);
  steps.step(0, [&engine, spheres]() {
    plainScene(engine);
    engine.graphics().setOcclusionCulling(false); // one is to come in front of the others
    spheres->push_back(engine.create("A", Desc(kSphere).at(-1, 0, -60)));
  });
  steps.step(3, [&engine, baseline]() { *baseline = statsOf(engine).drawCalls; });
  steps.step(0, [&engine, spheres]() {
    for (int i = 1; i < 8; ++i)
      spheres->push_back(engine.create("S" + std::to_string(i), Desc(kSphere).at(-1.0f + i * 0.3f, 0, -60)));
  });
  steps.step(3, [&engine, baseline]() {
    CHECK_EQ(statsOf(engine).drawCalls, *baseline); // eight far spheres at one level: still one instanced draw
  });
  steps.step(0, [&engine, spheres]() { // one comes close: its own level
    placeAt(engine, (*spheres)[0], distanceForPixels(engine, (*spheres)[0].id(), 1, 2.0f));
  });
  steps.step(3, [&engine, baseline, spheres]() {
    CHECK_EQ(statsOf(engine).drawCalls, *baseline + 1);
    CHECK_EQ(engine.get<Model>((*spheres)[0].id()).lodLevel, 0);
    const Mesh &mesh = meshOf(engine, (*spheres)[0].id());
    CHECK_EQ(statsOf(engine).triangles, int(mesh.lodTriangles(0) + 7 * mesh.lodTriangles(mesh.lodCount() - 1)));
  });
}

TEST_CASE(lod_the_suns_shadow_pass_uses_the_level_the_model_is_drawn_at) {
  auto sphere = std::make_shared<GameEntity>();
  auto atFull = std::make_shared<int>(0);
  steps.step(0, [&engine, sphere]() {
    setUpCamera(engine);
    engine.graphics().setSsao(false);
    engine.graphics().setSsr(false);
    engine.entities()
        .create("Sun")
        .withTransform(glm::vec3(0.0f), glm::vec3(0.0f))
        .withLight(Light::directional(glm::vec3(0.0f, -1.0f, -0.5f)))
        .build();
    *sphere = engine.create("Sphere", Desc(kSphere).at(0, 0, -60));
  });
  steps.step(2, [&engine]() { renderOf(engine).resetCaches(); }); // nothing moves: they would not be drawn again
  steps.step(1, [&engine, sphere, atFull]() {
    // Far away: coarse in the lit pass and in the cascades alike
    const Mesh &mesh = meshOf(engine, sphere->id());
    const int level = engine.get<Model>(sphere->id()).lodLevel;
    CHECK(level >= 1);
    const int shadows = renderOf(engine).getShadowTriangles();
    CHECK(shadows > 0);
    CHECK_EQ(shadows % int(mesh.lodTriangles(level)), 0);
    *atFull = shadows / int(mesh.lodTriangles(level)); // the cascades that drew it
    CHECK_EQ(statsOf(engine).triangles, shadows + int(mesh.lodTriangles(level)));
    engine.get<Model>(sphere->id()).lod = false;
  });
  steps.step(2, [&engine]() { renderOf(engine).resetCaches(); });
  steps.step(1, [&engine, sphere, atFull]() {
    const Mesh &mesh = meshOf(engine, sphere->id());
    CHECK_EQ(renderOf(engine).getShadowTriangles(), *atFull * int(mesh.lodTriangles(0)));
  });
}

TEST_CASE(lod_no_cracks_open_between_the_parts_of_a_far_model) {
  const std::string dir = testing::tempDir("lod_cracks");
  auto full = std::make_shared<Mask>(), coarse = std::make_shared<Mask>();
  auto knight = std::make_shared<GameEntity>();
  steps.step(0, [&engine, knight]() {
    plainScene(engine);
    engine.graphics().setSkyColor(glm::vec3(0.0f, 0.0f, 0.0f));
    engine.graphics().setLodBias(0.0f);
    *knight = engine.create("Knight", Desc(kKnight).at(0, -1.0f, -14.0f));
  });
  shootMask(steps, engine, dir + "/full.bmp", full);
  steps.step(0, [&engine, knight]() {
    engine.graphics().setLodBias(RenderSystem::kMaxLodBias); // the coarsest level that fits within 8 pixels
    engine.get<Transform>(knight->id()).position.z = -14.0f;
  });
  shootMask(steps, engine, dir + "/coarse.bmp", coarse);
  steps.step(0, [&engine, knight, full, coarse]() {
    const Model &model = engine.get<Model>(knight->id());
    CHECK(model.lodLevel >= 2);
    CHECK(full->count() > 1000);
    CHECK(coarse->count() > 1000);
    printf("[lod] cracks: level %d, silhouette %d vs %d pixels, holes %d vs %d, overlap %.3f\n", model.lodLevel,
           coarse->count(), full->count(), holes(*coarse), holes(*full), overlap(*coarse, *full));
    // Holes in the silhouette, as many as at full detail give or take a stray pixel here and there
    CHECK(holes(*coarse) <= holes(*full) + full->count() / 100);
    // And the same shape
    CHECK(overlap(*coarse, *full) > 0.93f);
  });
}

TEST_CASE(lod_a_far_skinned_model_keeps_its_pose) {
  const std::string dir = testing::tempDir("lod_pose");
  auto walkFull = std::make_shared<Mask>(), walkCoarse = std::make_shared<Mask>(), runCoarse = std::make_shared<Mask>();
  auto knight = std::make_shared<GameEntity>();
  steps.step(0, [&engine, knight]() {
    plainScene(engine);
    engine.graphics().setSkyColor(glm::vec3(0.0f, 0.0f, 0.0f));
    engine.graphics().setLodBias(0.0f);
    *knight = engine.create("Knight", Desc(kKnight).at(0, -1.0f, -14.0f));
    engine.entity(knight->id()).play("Walking_A", 0.0f);
    Animator &animator = engine.get<Animator>(knight->id());
    animator.time = 0.3f;
    animator.speed = 0.0f;
    animator.playing = false;
  });
  shootMask(steps, engine, dir + "/walkFull.bmp", walkFull);
  steps.step(0, [&engine]() { engine.graphics().setLodBias(RenderSystem::kMaxLodBias); });
  shootMask(steps, engine, dir + "/walkCoarse.bmp", walkCoarse);
  steps.step(0, [&engine, knight]() {
    engine.entity(knight->id()).play("1H_Melee_Attack_Chop", 0.0f);
    Animator &animator = engine.get<Animator>(knight->id());
    animator.time = 0.5f;
    animator.speed = 0.0f;
    animator.playing = false;
  });
  shootMask(steps, engine, dir + "/runCoarse.bmp", runCoarse);
  steps.step(0, [&engine, knight, walkFull, walkCoarse, runCoarse]() {
    CHECK(engine.get<Model>(knight->id()).lodLevel >= 2);
    const float same = overlap(*walkCoarse, *walkFull), other = overlap(*runCoarse, *walkFull);
    printf("[lod] pose: coarse vs full overlap %.3f, another pose %.3f\n", same, other);
    CHECK(same > 0.9f);          // the coarse level follows the pose it is in
    CHECK(other < same - 0.02f); // and it is the pose that makes the difference, not the level
  });
}

TEST_CASE(lod_the_switch_is_saved_in_scenes_only_when_off) {
  const std::string file = testing::tempDir("lod_scene") + "/lod_scene.json";
  engine.create("Kept", Desc(kSphere).at(0, 0, -3));
  GameEntity off = engine.create("Off", Desc(kSphere).at(2, 0, -3));
  engine.get<Model>(off.id()).lod = false;
  CHECK(testing::saveWholeScene(engine, file));

  std::ifstream in(file);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  size_t count = 0;
  for (size_t at = text.find("\"lod\""); at != std::string::npos; at = text.find("\"lod\"", at + 1))
    ++count;
  CHECK_EQ(int(count), 1);

  engine.get<Model>(off.id()).lod = true;
  engine.loadScene(file);
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(1, [&engine]() {
    CHECK(engine.get<Model>(engine.find("Kept").id()).lod);
    CHECK(!engine.get<Model>(engine.find("Off").id()).lod);
  });
}

TEST_CASE(lod_bias_is_a_player_setting) {
  CHECK_NEAR(engine.graphics().lodBias(), 1.0f, 1e-6f);
  CHECK(engine.settings().set("lodBias", 2.5));
  CHECK_NEAR(engine.graphics().lodBias(), 2.5f, 1e-6f);
  CHECK_EQ(engine.settings().label("lodBias"), std::string("2.50"));
  CHECK(engine.settings().set("lodBias", 0.0));
  CHECK_EQ(engine.settings().label("lodBias"), std::string("Off"));
  CHECK_NEAR(engine.graphics().lodBias(), 0.0f, 1e-6f);
  engine.settings().reset("lodBias");
  CHECK_NEAR(engine.graphics().lodBias(), 1.0f, 1e-6f);
}

TEST_CASE(lod_the_number_of_levels_can_be_chosen) {
  const std::string file = testing::tempDir("lod_number") + "/ball.obj";
  std::filesystem::copy_file(EngineConfig::resolveAsset(kSphere), file);
  Mesh::setLodLevels(99);
  CHECK_EQ(Mesh::lodLevels(), Mesh::kMaxLodLevels);
  const MeshData all = Mesh::parse(file);
  Mesh::setLodLevels(2);
  const MeshData two = Mesh::parse(file); // from the cache, which has them all
  CHECK(two.fromCache);
  CHECK_EQ(int(two.lods.size()), 2);
  CHECK_EQ(two.indices.size(), size_t(two.lods.back().range.start + two.lods.back().range.count));
  CHECK(two.lods.back().triangles < two.lods.front().triangles);
  CHECK(two.indices.size() < all.indices.size());
  Mesh::setLodLevels(0);
  CHECK(Mesh::parse(file).lods.empty());
  Mesh::setLodLevels(Mesh::kMaxLodLevels);
  const MeshData again = Mesh::parse(file);
  CHECK_EQ(again.lods.size(), all.lods.size());
  CHECK(again.indices == all.indices);
}

// A change of the number reaches the models already there, a posed one too, and they draw what they have now
TEST_CASE(lod_a_new_number_of_levels_reaches_loaded_models) {
  auto sphere = std::make_shared<GameEntity>(), knight = std::make_shared<GameEntity>();
  auto box = std::make_shared<GameEntity>();
  auto full = std::make_shared<uint32_t>(0);
  auto boxRevision = std::make_shared<uint64_t>(0);
  steps.step(0, [&engine, sphere, knight, box]() {
    plainScene(engine);
    *sphere = engine.create("Sphere", Desc(kSphere).at(0, 0, -60));
    *knight = engine.create("Knight", Desc(kKnight).at(1, 0, -60));
    *box = engine.create("Box", Desc("box").at(0, 0, 60)); // behind the camera, and too small to have any
  });
  steps.step(3, [&engine, sphere, box, full, boxRevision]() {
    *boxRevision = meshOf(engine, box->id()).revision();
    *full = meshOf(engine, sphere->id()).lodTriangles(0);
    CHECK(engine.get<Model>(sphere->id()).lodLevel > 1);
    engine.graphics().setLodLevels(1);
  });
  steps.until(
      [&engine, sphere, knight]() {
        return meshOf(engine, sphere->id()).lodCount() == 2 && meshOf(engine, knight->id()).lodCount() == 2;
      },
      "both have one", 120);
  steps.step(2, [&engine, sphere, knight, full]() {
    CHECK_EQ(meshOf(engine, sphere->id()).lodTriangles(0), *full);
    CHECK_EQ(engine.get<Model>(sphere->id()).lodLevel, 1);
    CHECK_EQ(statsOf(engine).triangles,
             int(meshOf(engine, sphere->id()).lodTriangles(1) + meshOf(engine, knight->id()).lodTriangles(1)));
    engine.graphics().setLodLevels(0);
  });
  steps.until(
      [&engine, sphere, knight]() {
        return meshOf(engine, sphere->id()).lodCount() == 1 && meshOf(engine, knight->id()).lodCount() == 1;
      },
      "neither has any", 120);
  steps.step(2, [&engine, full, box, boxRevision]() {
    CHECK(statsOf(engine).triangles > int(*full));
    CHECK_EQ(meshOf(engine, box->id()).revision(), *boxRevision); // left alone
  });
}

// Waves need the vertices a flat sheet could do without: near, it keeps them
TEST_CASE(lod_a_surface_its_shader_moves_keeps_its_vertices_near) {
  const std::string dir = testing::tempDir("lod_waves"), sheet = dir + "/sheet.obj", shader = dir + "/waves.glsl";
  {
    std::ofstream out(sheet);
    constexpr int n = 40;
    for (int z = 0; z <= n; ++z)
      for (int x = 0; x <= n; ++x)
        out << "v " << x * 0.1f - 2.0f << " 0 " << z * 0.1f - 2.0f << '\n';
    for (int z = 0; z < n; ++z)
      for (int x = 0; x < n; ++x) {
        const int a = z * (n + 1) + x + 1, b = a + n + 1;
        out << "f " << a << ' ' << b << ' ' << b + 1 << "\nf " << a << ' ' << b + 1 << ' ' << a + 1 << '\n';
      }
    std::ofstream(shader) << "void vertex(inout VertexData v) { v.position.y += 0.2 * sin(v.position.x * 3.0); }\n";
  }
  auto still = std::make_shared<GameEntity>(), waves = std::make_shared<GameEntity>();
  steps.step(0, [&engine, sheet, shader, still, waves]() {
    plainScene(engine);
    *still = engine.create("Still", Desc(sheet).at(-2.2f, -1, -6));
    *waves = engine.create("Waves", Desc(sheet).at(2.2f, -1, -6));
    waves->setShader(shader);
  });
  steps.step(3, [&engine, still, waves]() {
    CHECK(engine.get<Model>(still->id()).lodLevel > 0); // flat: nothing is lost
    CHECK_EQ(engine.get<Model>(waves->id()).lodLevel, 0);
    placeAt(engine, *waves, 400.0f);
  });
  steps.step(3, [&engine, waves]() { CHECK(engine.get<Model>(waves->id()).lodLevel > 0); });
}

namespace {
constexpr int kLeaves = 1200;
enum class Cut { Leaves, Solid, Fence, TwoSided };

// A crown of leaves: cards of two triangles, facing all ways within a ball of 3 units, their picture cut out. Or the
// same with no cut-out, a fence (as many upright panels in a row), or each leaf twice, its back on its own.
std::string writeCrown(const std::string &file, Cut cut = Cut::Leaves) {
  const bool cutOut = cut != Cut::Solid;
  std::vector<float> positions, normals, uvs;
  std::vector<uint32_t> indices;
  for (int leaf = 0; leaf < kLeaves; ++leaf) {
    const int i = cut == Cut::TwoSided ? leaf / 2 * 2 : leaf;
    const float turn = 2.399963f * i, height = 1.0f - 2.0f * (i + 0.5f) / kLeaves,
                flat = std::sqrt(1 - height * height);
    const glm::vec3 out(flat * std::cos(turn), height, flat * std::sin(turn));
    glm::vec3 center = out * (1.5f + 1.5f * float(i * 7 % 13) / 13.0f);
    glm::vec3 right = glm::normalize(glm::cross(out, glm::vec3(0.1f, 1.0f, 0.2f))) * 0.15f,
              up = glm::normalize(glm::cross(right, out)) * 0.15f;
    if (cut == Cut::Fence) {
      center = glm::vec3(i * 0.005f - 3.0f, 0.0f, 0.0f);
      right = glm::vec3(0.0025f, 0.0f, 0.0f);
      up = glm::vec3(0.0f, 1.0f, 0.0f);
    }
    if (leaf != i)
      right = -right; // faces the other way, in the same place
    const uint32_t first = static_cast<uint32_t>(positions.size() / 3);
    for (const glm::vec2 corner : {glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1), glm::vec2(0, 1)}) {
      const glm::vec3 at = center + right * (corner.x * 2 - 1) + up * (corner.y * 2 - 1);
      positions.insert(positions.end(), {at.x, at.y, at.z});
      normals.insert(normals.end(), {out.x, out.y, out.z});
      uvs.insert(uvs.end(), {corner.x, corner.y});
    }
    indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
  }
  std::string bin;
  nlohmann::json views = nlohmann::json::array();
  const auto add = [&](const void *data, size_t bytes) {
    views.push_back({{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", bytes}});
    bin.append(static_cast<const char *>(data), bytes);
  };
  add(positions.data(), positions.size() * 4);
  add(normals.data(), normals.size() * 4);
  add(uvs.data(), uvs.size() * 4);
  add(indices.data(), indices.size() * 4);
  const int vertices = kLeaves * 4;
  nlohmann::json json = {
      {"asset", {{"version", "2.0"}}},
      {"scene", 0},
      {"scenes", {{{"nodes", {0}}}}},
      {"nodes", {{{"mesh", 0}}}},
      {"materials", {{{"name", "leaves"}, {"alphaMode", cutOut ? "MASK" : "OPAQUE"}, {"doubleSided", true}}}},
      {"meshes",
       {{{"primitives",
          {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"TEXCOORD_0", 2}}}, {"indices", 3}, {"material", 0}}}}}}},
      {"accessors",
       {{{"bufferView", 0},
         {"componentType", 5126},
         {"count", vertices},
         {"type", "VEC3"},
         {"min", {-4, -4, -4}},
         {"max", {4, 4, 4}}},
        {{"bufferView", 1}, {"componentType", 5126}, {"count", vertices}, {"type", "VEC3"}},
        {{"bufferView", 2}, {"componentType", 5126}, {"count", vertices}, {"type", "VEC2"}},
        {{"bufferView", 3}, {"componentType", 5125}, {"count", kLeaves * 6}, {"type", "SCALAR"}}}},
      {"bufferViews", views},
      {"buffers", {{{"byteLength", bin.size()}}}}};
  std::string text = json.dump();
  text.resize((text.size() + 3) / 4 * 4, ' ');
  std::ofstream out(file, std::ios::binary);
  const auto word = [&](uint32_t value) { out.write(reinterpret_cast<const char *>(&value), 4); };
  word(0x46546C67), word(2), word(static_cast<uint32_t>(28 + text.size() + bin.size()));
  word(static_cast<uint32_t>(text.size())), word(0x4E4F534A);
  out << text;
  word(static_cast<uint32_t>(bin.size())), word(0x004E4942);
  out << bin;
  return file;
}

// The area of the triangles of a range, whose vertices may be the levels' own
float areaOf(const MeshData &data, uint32_t start, uint32_t count) {
  const auto at = [&](uint32_t index) {
    const uint32_t vertex = data.indices[index];
    return vertex < data.vertices.size() ? data.vertices[vertex].position
                                         : data.lodVertices.at(vertex - data.vertices.size()).position;
  };
  float area = 0.0f;
  for (uint32_t i = start; i + 2 < start + count; i += 3)
    area += 0.5f * glm::length(glm::cross(at(i + 1) - at(i), at(i + 2) - at(i)));
  return area;
}
} // namespace

// Leaves cannot be simplified: the levels draw fewer of them, larger, and the crown stays as full
TEST_CASE(lod_leaves_get_fewer_and_larger) {
  const std::string dir = testing::tempDir("lod_leaves");
  const MeshData crown = Mesh::parse(writeCrown(dir + "/crown.glb"));
  CHECK(crown.loaded);
  CHECK(crown.lods.size() >= 2);
  CHECK(!crown.lodVertices.empty());
  const uint32_t base = kLeaves * 6;
  const float full = areaOf(crown, 0, base);
  uint32_t before = kLeaves * 2;
  for (const MeshLod &lod : crown.lods) {
    CHECK(lod.triangles < before);
    before = lod.triangles;
    CHECK_EQ(lod.triangles % 2, 0u); // whole cards
    CHECK_NEAR(areaOf(crown, lod.range.start, lod.range.count) / full, 1.0f, 0.1f);
  }
  CHECK(before <= kLeaves / 2); // the last has a quarter of them at most
  for (const LodVertex &vertex : crown.lodVertices) {
    CHECK(vertex.of < crown.vertices.size());
    if (glm::length(vertex.position) > 4.0f) {
      CHECK(false); // out of the crown
      break;
    }
  }
  // What picking and physics use is the original
  CHECK_EQ(crown.collisionIndices.size(), size_t(base));

  // The same from the cache
  const MeshData again = Mesh::parse(dir + "/crown.glb");
  CHECK(again.fromCache);
  CHECK(again.indices == crown.indices);
  CHECK_EQ(again.lodVertices.size(), crown.lodVertices.size());
  for (size_t i = 0; i < std::min(again.lodVertices.size(), crown.lodVertices.size()); ++i)
    if (again.lodVertices[i].of != crown.lodVertices[i].of ||
        again.lodVertices[i].position != crown.lodVertices[i].position) {
      CHECK(false);
      break;
    }

  // Cards without a cut-out picture are not leaves
  CHECK(Mesh::parse(writeCrown(dir + "/cards.glb", Cut::Solid)).lodVertices.empty());
  // Nor are the panels of a fence: one gone would be missed
  CHECK(Mesh::parse(writeCrown(dir + "/fence.glb", Cut::Fence)).lodVertices.empty());

  // A leaf's two sides go or stay together
  const MeshData twoSided = Mesh::parse(writeCrown(dir + "/sides.glb", Cut::TwoSided));
  CHECK(!twoSided.lods.empty());
  for (const MeshLod &lod : twoSided.lods) {
    std::map<std::tuple<float, float, float>, int> sides;
    for (uint32_t i = lod.range.start; i + 5 < lod.range.start + lod.range.count; i += 6) {
      const auto at = [&](uint32_t k) {
        return twoSided.lodVertices.at(twoSided.indices[k] - twoSided.vertices.size()).position;
      };
      const glm::vec3 middle = glm::round((at(i) + at(i + 2)) * 500.0f);
      ++sides[{middle.x, middle.y, middle.z}];
    }
    const auto alone = std::count_if(sides.begin(), sides.end(), [](const auto &side) { return side.second % 2; });
    CHECK(alone * 20 <= int(sides.size())); // (rounding may part a few)
  }
}

TEST_CASE(lod_a_far_crown_is_as_full) {
  const std::string dir = testing::tempDir("lod_crown");
  const std::string file = writeCrown(dir + "/crown.glb");
  auto tree = std::make_shared<GameEntity>();
  auto fine = std::make_shared<Mask>(), coarse = std::make_shared<Mask>();
  steps.step(0, [&engine, tree, file]() {
    plainScene(engine);
    *tree = engine.create("Tree", Desc(file).at(0, 0, -45));
    engine.get<Model>(tree->id()).lod = false;
  });
  steps.step(2, [&engine, tree]() { CHECK_EQ(engine.get<Model>(tree->id()).lodLevel, 0); });
  shootMask(steps, engine, dir + "/fine.bmp", fine);
  steps.step(0, [&engine, tree]() { engine.get<Model>(tree->id()).lod = true; });
  steps.step(3, [&engine, tree]() { CHECK(engine.get<Model>(tree->id()).lodLevel >= 1); });
  shootMask(steps, engine, dir + "/coarse.bmp", coarse);
  steps.step(0, [fine, coarse]() {
    const auto count = [](const Mask &mask) { return std::count(mask.inside.begin(), mask.inside.end(), 1); };
    CHECK(count(*fine) > 100);
    CHECK_NEAR(float(count(*coarse)) / float(count(*fine)), 1.0f, 0.15f);
  });
}
