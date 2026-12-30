// Engine: baked lighting (see components/lightmap.h and components/lightProbeVolume.h). A bake copies the open scenes'
// static models, the lights that are not real-time and the sky for the path tracer (rendering/lightBaker.h), which
// works in the background, and puts what it found into the lightmaps' and light probe volumes' files. What comes before
// is slow for a large scene too, so it goes by steps, a little each frame, with the slowest on other threads (see
// LightingBakeSetup::step).

#include "engine/engine.h"

#include "components/animationStateMachine.h"
#include "components/behavior.h"
#include "components/hidden.h"
#include "components/lightPlacement.h"
#include "components/lightProbeVolume.h"
#include "components/lightmap.h"
#include "components/model.h"
#include "components/name.h"
#include "components/terrain.h"
#include "foundation/config.h"
#include "foundation/logger.h"
#include "rendering/lightBaker.h"
#include "rendering/resources/material.h"
#include "rendering/resources/mesh.h"
#include "rendering/resources/texturePicture.h"
#include "rendering/resources/textureUploader.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include "systems/render/sceneSky.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <future>
#include <glm/gtc/packing.hpp>
#include <limits>
#include <map>
#include <set>

// A bake under way: the path tracer, and where each thing it makes goes
struct Engine::LightingBake {
  struct Volume {
    Entity entity;
    LightProbeData data; // all but the points
  };
  struct Map {
    Entity entity;
    LightmapData data; // all but the texels
  };
  struct Rect { // a surface of the baker's
    size_t map;
    int page, x, y;
  };
  std::vector<Volume> volumes; // in the order of the baker's grids
  std::vector<Map> maps;
  std::vector<Rect> rects;
  std::unique_ptr<LightingBakeSetup> setup; // until there is a baker
  std::unique_ptr<LightBaker> baker;
  std::string note;                 // for the report, when it ends
  std::vector<BakedLightId> lights; // the baker's
  std::chrono::steady_clock::time_point start;

  LightingBake();
  ~LightingBake();
};

namespace {
constexpr int kSmallestSurface = 8; // texels across
constexpr int kLargestSurface = 1024;
// A model that is mostly cut-out cards, and more triangles than this, is a plant: each leaf would take its own piece of
// the lightmap, for a light that shows no better than the probes'
constexpr uint32_t kPlantTriangles = 500;
// What only blocks and bounces the light is as simple as its shape changes no more than this, in the world
constexpr float kBlockerError = 0.05f;
constexpr int kUnwrapsAtOnce = 3;

uint64_t hashBytes(const void *data, size_t size, uint64_t hash) {
  const auto *bytes = static_cast<const unsigned char *>(data);
  for (size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}
// To a thousandth, so a value that went through a scene file still counts as the same
void mix(uint64_t &hash, float value) {
  const int64_t rounded = std::isfinite(value) ? std::llround(std::clamp(value, -1e12f, 1e12f) * 1000.0) : 0;
  hash = hashBytes(&rounded, sizeof(rounded), hash);
}
void mix(uint64_t &hash, const glm::vec3 &value) {
  mix(hash, value.x);
  mix(hash, value.y);
  mix(hash, value.z);
}
void mix(uint64_t &hash, const std::string &text) { hash = hashBytes(text.data(), text.size(), hash); }
constexpr uint64_t kHashStart = 1469598103934665603ull;

std::string fileSafe(const std::string &name, const std::string &fallback) {
  std::string safe;
  for (unsigned char c : name)
    safe += (std::isalnum(c) || c == '-' || c == '_') ? static_cast<char>(c) : '_';
  return safe.empty() ? fallback : safe;
}

// A texture's average color, as it is stored
glm::vec3 averageColor(gpu::Texture texture) {
  const TexturePicture picture = readPicture(texture, 1);
  if (picture.pixels.empty())
    return glm::vec3(0.5f);
  glm::vec3 sum(0.0f); // one color, unless the texture has no smaller levels
  for (const glm::u8vec4 &pixel : picture.pixels)
    sum += glm::vec3(pixel);
  return sum / (255.0f * static_cast<float>(picture.pixels.size()));
}

// A surface waiting for its place on a page
struct Piece {
  size_t surface;
  float wanted;         // texels along a unit of its coordinates
  glm::vec2 most{0.0f}; // of its coordinates
  float across = 0.0f;  // the texels it gets
  int width = 0, height = 0;
  int page = 0, x = 0, y = 0;

  // `share` of the texels it wants
  void size(float share) {
    across = std::clamp(wanted * share, static_cast<float>(kSmallestSurface), static_cast<float>(kLargestSurface - 2));
    width = std::clamp(static_cast<int>(std::ceil(most.x * across)) + 2, 1, kLargestSurface); // a texel all around
    height = std::clamp(static_cast<int>(std::ceil(most.y * across)) + 2, 1, kLargestSurface);
  }
};
// Places the pieces in rows on square pages: how many pages it takes (a piece must fit a page)
int packPages(std::vector<Piece *> &pieces, int size) {
  std::stable_sort(pieces.begin(), pieces.end(), [](const Piece *a, const Piece *b) { return a->height > b->height; });
  int page = 0, x = 0, y = 0, row = 0;
  for (Piece *piece : pieces) {
    if (x + piece->width > size) {
      x = 0;
      y += row;
      row = 0;
    }
    if (y + piece->height > size) {
      ++page;
      x = y = row = 0;
    }
    piece->page = page;
    piece->x = x;
    piece->y = y;
    x += piece->width;
    row = std::max(row, piece->height);
  }
  return page + 1;
}
} // namespace

// Where a baked file goes: its own bakedPath (`current`) when the project chose one (absolute, or starting with ../;
// only one that ends as such a file does, so that a scene cannot have a bake write over some other file), else
// lighting/<scene file name>/<entity name><extension> relative to assets/
std::string Engine::lightingFile(Entity entity, const std::string &current, const char *extension) {
  const std::filesystem::path chosen(current);
  if ((chosen.is_absolute() || current.compare(0, 3, "../") == 0) && chosen.extension() == extension)
    return current;
  std::string stem = "untitled";
  const int scene = m_entityManager.sceneOf(entity);
  if (const EntityManager::Scene *open = m_entityManager.findScene(scene))
    if (!open->path.empty())
      stem = fileSafe(std::filesystem::path(open->path).stem().string(), "scene");
  auto nameOf = [&](Entity each) {
    const Name *name = m_componentManager.tryGet<Name>(each);
    return fileSafe(name ? name->name : std::string(), "lighting");
  };
  std::string name = nameOf(entity);
  auto other = [&](Entity each) {
    if (each < entity && m_entityManager.sceneOf(each) == scene && nameOf(each) == nameOf(entity))
      name = nameOf(entity) + "_" + std::to_string(entity);
  };
  m_componentManager.forEachComponent<LightProbeVolume>([&](Entity each, LightProbeVolume &) { other(each); });
  m_componentManager.forEachComponent<Lightmap>([&](Entity each, Lightmap &) { other(each); });
  return "lighting/" + stem + "/" + name + extension;
}

// Everything a bake depends on in the scenes: a sum, so the order of the entities does not matter
uint64_t Engine::lightingSceneHash() {
  uint64_t scene = 0;
  auto &resources = m_systemManager.getSystem<ResourceSystem>();
  m_componentManager.forEachComponent<Model>([&](Entity id, Model &model) {
    const Transform *transform = m_componentManager.tryGet<Transform>(id);
    if (!transform || has<Hidden>(id) || !m_editing.isStaticModel(id))
      return;
    uint64_t one = kHashStart;
    mix(one, transform->position);
    mix(one, transform->rotation);
    mix(one, transform->scale);
    mix(one, model.opacity);
    mix(one, model.lightmapScale);
    const Mesh &mesh = resources.getMesh(model.meshHandle);
    mix(one, mesh.getBoundsCenter());
    mix(one, mesh.getBoundsRadius());
    for (uint32_t handle : model.materialHandles) {
      const Material &material = resources.getMaterial(handle);
      mix(one, material.getDiffuseColor());
      mix(one, glm::vec3(material.getBaseColorFactor()));
      mix(one, material.getEmissionColor() * material.getEmissionStrength());
    }
    scene += one;
  });
  m_componentManager.forEachComponent<Terrain>([&](Entity id, Terrain &ground) {
    const Transform *transform = m_componentManager.tryGet<Transform>(id);
    if (!transform || has<Hidden>(id) || !ground.data)
      return;
    uint64_t one = kHashStart + 3;
    mix(one, transform->position);
    mix(one, ground.size);
    mix(one, ground.height);
    for (const TerrainLayer &layer : ground.layers)
      mix(one, layer.color);
    // All of its heights, once per change: the editor asks often whether a bake is old
    auto &[edit, heights] = m_terrainHashes[id];
    if (edit != ground.data->edit) {
      edit = ground.data->edit;
      heights = ground.data->contentHash();
    }
    mix(one, static_cast<float>(heights & 0xffffff));
    scene += one;
  });
  m_componentManager.forEachComponent<Light>([&](Entity id, Light &light) {
    if (light.mode == LightMode::Realtime)
      return;
    const Transform *transform = m_componentManager.tryGet<Transform>(id);
    uint64_t one = kHashStart + 1;
    mix(one, static_cast<float>(light.type));
    mix(one, static_cast<float>(light.mode));
    if (light.flicker != LightFlicker::None)
      mix(one, 1.0f);
    mix(one, lightWorldPosition(light, transform));
    mix(one, lightWorldDirection(light, transform));
    mix(one, light.color);
    mix(one, light.intensity);
    mix(one, glm::vec3(light.range, light.cutOff, light.outerCutOff));
    mix(one, light.castShadows ? 1.0f : 0.0f);
    scene += one;
  });
  if (const Skybox *sky = findSceneSky(m_componentManager, &m_entityManager)) {
    uint64_t one = kHashStart + 2;
    mix(one, sky->path);
    mix(one, sky->color);
    mix(one, glm::vec3(sky->intensity, sky->rotation, sky->environmentIntensity));
    scene += one;
  }
  return scene;
}

uint64_t Engine::lightVolumeHash(Entity entity) {
  const LightProbeVolume &volume = m_componentManager.get<LightProbeVolume>(entity);
  uint64_t hash = kHashStart;
  mix(hash, m_componentManager.get<Transform>(entity).position);
  mix(hash, volume.size);
  mix(hash, glm::vec3(volume.pointCounts()));
  const uint64_t scene = lightingSceneHash();
  return hashBytes(&scene, sizeof(scene), hash);
}

uint64_t Engine::lightmapHash(Entity entity) {
  const Lightmap &lightmap = m_componentManager.get<Lightmap>(entity);
  uint64_t hash = kHashStart;
  mix(hash, lightmap.texelsPerUnit);
  mix(hash, static_cast<float>(lightmap.bounces));
  const uint64_t scene = lightingSceneHash();
  return hashBytes(&scene, sizeof(scene), hash);
}

// Gathers what a bake starts from: the open scenes for the path tracer, and where each surface goes on the lightmaps
struct Engine::LightingBakeSetup {
  LightingBakeSetup(Engine &engine, LightingBake &bake)
      : engine(engine), bake(bake), resources(engine.m_systemManager.getSystem<ResourceSystem>()),
        gamma(engine.m_systemManager.getSystem<StateSystem>().isToggled(Toggle::GammaCorrect)) {}

  ~LightingBakeSetup() {
    stop = true;
    if (placing.valid()) // it reads and writes the members
      placing.wait();
  } // (the unwraps have what they read, and their futures wait for them)

  // False, and says why, when there is nothing to bake
  bool findTargets();
  // Goes on for about this long, on the main thread; true when it is done, and the bake has its baker. `wait`: until it
  // is.
  bool step(double milliseconds, bool wait);
  // How far it is, for people
  std::string doing() const;

private:
  // The steps: the meshes one by one (their lightmap coordinates on other threads, then their triangles), what there is
  // in the scene, its triangles in the world and their places on the lightmaps (on another thread), the lights
  enum class Stage { Meshes, Triangles, Done };
  Stage stage = Stage::Meshes;
  std::atomic<bool> stop{false};

  // The triangles of a mesh, at a level of detail, as the bake reads them
  struct Shape {
    std::shared_ptr<const MeshGeometry> geometry;
    std::vector<IndexRange> parts;
    uint64_t revision = 0;
  };
  struct Unwrapped {
    std::shared_ptr<const LightmapUvs> uvs;
    MeshData mesh;
  };
  struct Unwrap {
    uint32_t mesh;
    uint64_t revision;
    std::future<Unwrapped> result;
  };
  // A model, on its way to being triangles
  struct Placed {
    Entity entity;
    std::shared_ptr<const MeshGeometry> geometry;
    struct Part {
      IndexRange range;
      uint32_t material;
    };
    std::vector<Part> parts;
    glm::mat4 toWorld;
    // When it has a lightmap
    std::shared_ptr<const LightmapUvs> uvs;
    size_t map = 0;
    float lightmapScale = 1.0f;
    Transform transform;
    std::string path;
    uint32_t mesh = 0;
  };
  struct Want { // of a mesh
    bool uvs = false;
    float coarsest = std::numeric_limits<float>::max(); // the lightmap at worst, in texels along a unit of its own
    std::set<int> levels;
  };

  bool isBaked(Entity entity, const Model &model);
  bool hasLightmap(Entity entity, const Model &model, const Mesh &mesh);
  // What a model that has no lightmap is taken as
  static int blockerLevel(const Mesh &mesh, const Transform &transform);
  void findWants();
  void startUnwrap(uint32_t handle, float coarsest);
  void takeUnwrap(Unwrap &unwrap);
  void addSky();
  void addModels();
  void addTerrains();
  void placeModels(); // on another thread, as the next
  void placeOnPages();
  void addLights();
  void chooseShadowChannels();
  void chooseFlickerSlots();
  void finishMaps();

  struct Shadowed { // a mixed light that wants a channel of the masks
    size_t light;
    float weight;
  };
  // The size of a surface's triangles, for how many texels it gets
  struct Extent {
    double area = 0.0, wanted = 0.0; // in the world; that, times how many units a unit of the lightmap covers
  };

  glm::vec3 toLinear(const glm::vec3 &color) const {
    return gamma ? glm::pow(glm::max(color, glm::vec3(0.0f)), glm::vec3(2.2f)) : color;
  }
  glm::vec3 averageOf(gpu::Texture texture);
  uint32_t materialFor(uint32_t handle);
  Extent addTriangles(const Placed &placed, std::vector<glm::vec2> *uvs);
  void addSurface(LightBakeSurface surface, const Extent &extent, const Placed &placed);

  Engine &engine;
  LightingBake &bake;
  ResourceSystem &resources;
  const bool gamma;

  LightBakeScene scene;
  LightBakeSettings settings;
  std::vector<LightBakeGrid> grids;
  std::vector<LightBakeSurface> surfaces;

  std::unordered_map<int, size_t> mapOf; // a scene's lightmap
  std::unordered_map<gpu::Texture, glm::vec3> averages;
  std::unordered_map<uint32_t, uint32_t> materialOf;
  std::vector<Piece> pieces;
  std::vector<float> texelsPerUnit; // of each map
  std::map<uint32_t, Want> wants;   // by the mesh's handle
  size_t meshCount = 0;             // of the ones whose turn came
  std::map<std::pair<uint32_t, int>, Shape> shapes;
  std::vector<Unwrap> unwraps;
  std::set<uint32_t> cannot; // no coordinates can be made for them
  std::vector<Placed> placed;
  std::future<void> placing;
  std::vector<std::unordered_map<uint32_t, uint32_t>> meshesOf; // per map, by handle: in LightmapData::meshes
  std::vector<Shadowed> shadowed;
  std::vector<size_t> flickering; // in scene.lights
  std::vector<LightmapData::BakedLight> known;
  int channels = 0, flickerLayers = 0;
};

Engine::LightingBake::LightingBake() = default;
Engine::LightingBake::~LightingBake() {
  setup.reset(); // first: its thread writes the other members
}

// The light probe volumes and the lightmaps to fill
bool Engine::LightingBakeSetup::findTargets() {
  engine.m_componentManager.forEachComponent<LightProbeVolume>([&](Entity entity, LightProbeVolume &volume) {
    const Transform *transform = engine.m_componentManager.tryGet<Transform>(entity);
    if (!transform || engine.has<Hidden>(entity))
      return;
    LightingBake::Volume job;
    job.entity = entity;
    job.data.counts = volume.pointCounts();
    const glm::vec3 half = glm::max(volume.size, glm::vec3(0.01f)) * 0.5f;
    job.data.lo = transform->position - half;
    job.data.hi = transform->position + half;
    job.data.hash = engine.lightVolumeHash(entity);
    grids.push_back({job.data.counts, job.data.lo, job.data.hi});
    bake.volumes.push_back(std::move(job));
  });
  engine.m_componentManager.forEachComponent<Lightmap>([&](Entity entity, Lightmap &lightmap) {
    if (engine.has<Hidden>(entity))
      return;
    if (!mapOf.emplace(engine.m_entityManager.sceneOf(entity), bake.maps.size()).second) {
      LOG_W("[Lighting] A scene has more than one Lightmap; entity %d's is not used", entity);
      return;
    }
    if (bake.maps.empty())
      settings = {lightmap.samples, lightmap.bounces};
    LightingBake::Map map;
    map.entity = entity;
    map.data.hash = engine.lightmapHash(entity);
    bake.maps.push_back(std::move(map));
    texelsPerUnit.push_back(std::clamp(lightmap.texelsPerUnit, 0.05f, 256.0f));
  });
  if (bake.volumes.empty() && bake.maps.empty()) {
    LOG_W("[Lighting] Nothing to bake: the open scenes have no Lightmap and no Light Probe Volume");
    return false;
  }
  meshesOf.resize(bake.maps.size());
  return true;
}

void Engine::LightingBakeSetup::addSky() {
  engine.m_systemManager.getSystem<RenderSystem>().bakeSky(engine.m_componentManager, gamma, scene);
}

glm::vec3 Engine::LightingBakeSetup::averageOf(gpu::Texture texture) {
  const auto [found, added] = averages.try_emplace(texture);
  if (added)
    found->second = averageColor(texture);
  return found->second;
}

// A material's place in the scene, added the first time
uint32_t Engine::LightingBakeSetup::materialFor(uint32_t handle) {
  const auto [found, added] = materialOf.try_emplace(handle, static_cast<uint32_t>(scene.materials.size()));
  if (!added)
    return found->second;
  const Material &material = resources.getMaterial(handle);
  LightBakeScene::Material out;
  out.albedo = toLinear(material.hasDiffuseTexture()
                            ? averageOf(material.getDiffuse()) * glm::vec3(material.getBaseColorFactor())
                            : material.getDiffuseColor());
  out.emission = toLinear(material.getEmissionColor()) * material.getEmissionStrength();
  if (out.emission != glm::vec3(0.0f) && material.getEmission())
    out.emission *= toLinear(averageOf(material.getEmission()));
  if (material.isUnlit()) {
    out.emission = out.albedo;
    out.albedo = glm::vec3(0.0f);
  }
  out.albedo *= 1.0f - material.getMetallic();
  out.doubleSided = material.isDoubleSided();
  scene.materials.push_back(out);
  return found->second;
}

bool Engine::LightingBakeSetup::isBaked(Entity entity, const Model &model) {
  if (!engine.m_componentManager.has<Transform>(entity) || engine.has<Hidden>(entity) || model.opacity < 0.99f ||
      !engine.editing().isStaticModel(entity))
    return false;
  const Mesh &mesh = resources.getMesh(model.meshHandle);
  return mesh.isLoaded() && !mesh.isSkinned();
}

bool Engine::LightingBakeSetup::hasLightmap(Entity entity, const Model &model, const Mesh &mesh) {
  if (mapOf.count(engine.m_entityManager.sceneOf(entity)) == 0 || !(model.lightmapScale > 0.0f) ||
      model.materialHandles.empty() || cannot.count(model.meshHandle) > 0 ||
      resources.getMeshPath(model.meshHandle).empty())
    return false;
  const auto &parts = mesh.getSubmeshes();
  uint32_t cut = 0, all = 0;
  for (size_t part = 0; part < parts.size(); ++part) {
    const uint32_t handle = model.materialHandles[std::min(part, model.materialHandles.size() - 1)];
    const uint32_t triangles = parts[part].indexCount / 3;
    all += triangles;
    if (resources.getMaterial(handle).getAlphaMode() == AlphaMode::Mask)
      cut += triangles;
  }
  return all <= kPlantTriangles || cut * 2 <= all;
}

int Engine::LightingBakeSetup::blockerLevel(const Mesh &mesh, const Transform &transform) {
  const float scale = std::max({std::abs(transform.scale.x), std::abs(transform.scale.y), std::abs(transform.scale.z)});
  int level = 0;
  while (level + 1 < mesh.lodCount() && mesh.lodError(level + 1) * scale <= kBlockerError)
    ++level;
  return level;
}

// The meshes that are not ready: a scene can change while the others are being made so
void Engine::LightingBakeSetup::findWants() {
  wants.clear();
  engine.m_componentManager.forEachComponent<Model>([&](Entity entity, Model &model) {
    if (!isBaked(entity, model))
      return;
    const Mesh &mesh = resources.getMesh(model.meshHandle);
    const Transform &transform = engine.m_componentManager.get<Transform>(entity);
    const bool mapped = hasLightmap(entity, model, mesh);
    if (mapped && !mesh.lightmapUvs()) {
      Want &want = wants[model.meshHandle];
      want.uvs = true;
      const float scale = std::cbrt(std::abs(transform.scale.x * transform.scale.y * transform.scale.z));
      const float texels =
          texelsPerUnit[mapOf[engine.m_entityManager.sceneOf(entity)]] * std::min(model.lightmapScale, 64.0f) * scale;
      if (texels > 0.0f)
        want.coarsest = std::min(want.coarsest, texels);
      return;
    }
    const int level = mapped ? 0 : blockerLevel(mesh, transform);
    const auto shape = shapes.find({model.meshHandle, level});
    if (shape == shapes.end() || shape->second.revision != mesh.revision())
      wants[model.meshHandle].levels.insert(level);
  });
  meshCount = std::max(meshCount, wants.size());
}

void Engine::LightingBakeSetup::startUnwrap(uint32_t handle, float coarsest) {
  const Mesh &mesh = resources.getMesh(handle);
  auto geometry = std::make_shared<const MeshGeometry>(mesh.readGeometry());
  if (coarsest == std::numeric_limits<float>::max())
    coarsest = 0.0f;
  unwraps.push_back({handle, mesh.revision(),
                     std::async(std::launch::async, [this, geometry, coarsest, parts = mesh.getSubmeshes(),
                                                     materials = mesh.getMtlMaterials()]() {
                       Unwrapped made;
                       made.uvs = Mesh::makeLightmapUvs(*geometry, coarsest, &stop);
                       if (made.uvs && !stop)
                         made.mesh = Mesh::withLightmapUvs(*geometry, *made.uvs, parts, materials);
                       return made;
                     })});
}

void Engine::LightingBakeSetup::takeUnwrap(Unwrap &unwrap) {
  Unwrapped made = unwrap.result.get();
  if (!resources.hasMesh(unwrap.mesh) || resources.getMesh(unwrap.mesh).revision() != unwrap.revision)
    return; // it changed meanwhile: findWants() finds it again
  Mesh &mesh = resources.getMesh(unwrap.mesh);
  auto geometry = std::make_shared<MeshGeometry>();
  geometry->vertices = made.mesh.vertices;
  if (made.uvs)
    geometry->indices = made.uvs->indices;
  if (!made.uvs || !mesh.applyLightmapUvs(made.uvs, std::move(made.mesh))) {
    LOG_W("[Lighting] Cannot make lightmap coordinates for %s", resources.getMeshPath(unwrap.mesh).c_str());
    cannot.insert(unwrap.mesh);
    return;
  }
  Shape &shape = shapes[{unwrap.mesh, 0}];
  shape = {std::move(geometry), {}, mesh.revision()};
  for (size_t part = 0; part < mesh.getSubmeshes().size(); ++part)
    shape.parts.push_back(mesh.partRange(static_cast<uint32_t>(part), 0));
}

std::string Engine::LightingBakeSetup::doing() const {
  if (stage != Stage::Meshes)
    return "Putting the scene together";
  const size_t left = std::min(wants.size() + unwraps.size(), meshCount);
  return "Preparing the models, " + std::to_string(meshCount - left) + " of " + std::to_string(meshCount);
}

bool Engine::LightingBakeSetup::step(double milliseconds, bool wait) {
  const auto start = std::chrono::steady_clock::now();
  const auto timeLeft = [&]() {
    return wait ||
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() < milliseconds;
  };
  const auto ready = [&](const auto &future) {
    return wait || future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  };
  while (stage == Stage::Meshes && timeLeft()) {
    if (wants.empty() && unwraps.empty()) {
      findWants();
      if (!wants.empty())
        continue;
      TextureUploader::pump(static_cast<size_t>(-1)); // the textures whole, for their colors
      addSky();
      addModels();
      addTerrains();
      placing = std::async(std::launch::async, [this]() {
        placeModels();
        placeOnPages();
      });
      stage = Stage::Triangles;
      break;
    }
    const auto done = std::find_if(unwraps.begin(), unwraps.end(), [&](const Unwrap &one) {
      return one.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    const bool full = unwraps.size() >= kUnwrapsAtOnce;
    if (done != unwraps.end() || (wait && !unwraps.empty() && (full || wants.empty()))) {
      const auto one = done != unwraps.end() ? done : unwraps.begin();
      takeUnwrap(*one);
      unwraps.erase(one);
      continue;
    }
    const auto next =
        std::find_if(wants.begin(), wants.end(), [&](const auto &want) { return !full || !want.second.uvs; });
    if (next == wants.end())
      break; // all that is left is being made
    const auto [handle, want] = *next;
    wants.erase(next);
    if (!resources.hasMesh(handle))
      continue;
    if (want.uvs) // (its triangles, at other levels, come when it has them)
      startUnwrap(handle, want.coarsest);
    else
      for (int level : want.levels) {
        const Mesh &mesh = resources.getMesh(handle);
        Shape &shape = shapes[{handle, level}];
        shape = {std::make_shared<const MeshGeometry>(mesh.readGeometry(level)), {}, mesh.revision()};
        for (size_t part = 0; part < mesh.getSubmeshes().size(); ++part)
          shape.parts.push_back(mesh.partRange(static_cast<uint32_t>(part), level));
      }
  }
  if (stage == Stage::Triangles && ready(placing)) {
    placing.get();
    addLights();
    chooseShadowChannels();
    chooseFlickerSlots();
    finishMaps();
    bake.baker = std::make_unique<LightBaker>(std::move(scene), settings, std::move(surfaces), std::move(grids));
    stage = Stage::Done;
  }
  return stage == Stage::Done;
}

void Engine::LightingBakeSetup::addModels() {
  engine.m_componentManager.forEachComponent<Model>([&](Entity entity, Model &model) {
    if (!isBaked(entity, model) || model.materialHandles.empty())
      return;
    const Mesh &mesh = resources.getMesh(model.meshHandle);
    const Transform &transform = engine.m_componentManager.get<Transform>(entity);
    Placed one;
    one.entity = entity;
    one.toWorld = TransformSystem::calculateModelMatrix(transform);
    if (std::abs(glm::determinant(glm::mat3(one.toWorld))) < 1e-12f)
      return; // flat: no normals, and nothing of it to see
    const bool mapped = hasLightmap(entity, model, mesh);
    const Shape &shape = shapes.at({model.meshHandle, mapped ? 0 : blockerLevel(mesh, transform)});
    one.geometry = shape.geometry;
    for (size_t part = 0; part < shape.parts.size(); ++part) {
      if (!model.isPartVisible(part))
        continue;
      const uint32_t handle = model.materialHandles[std::min(part, model.materialHandles.size() - 1)];
      if (resources.getMaterial(handle).getAlphaMode() != AlphaMode::Blend) // else see-through: light goes by
        one.parts.push_back({shape.parts[part], materialFor(handle)});
    }
    if (mapped) {
      one.uvs = mesh.lightmapUvs();
      one.map = mapOf[engine.m_entityManager.sceneOf(entity)];
      one.lightmapScale = std::min(model.lightmapScale, 64.0f);
      one.transform = transform;
      one.path = EngineConfig::relativePath(resources.getMeshPath(model.meshHandle));
      one.mesh = model.meshHandle;
    }
    placed.push_back(std::move(one));
  });
  shapes.clear();
}

void Engine::LightingBakeSetup::placeModels() {
  size_t triangles = scene.triangles.size();
  for (const Placed &one : placed)
    for (const Placed::Part &part : one.parts)
      triangles += part.range.count / 3;
  scene.triangles.reserve(triangles);
  for (const Placed &one : placed) {
    if (stop)
      return;
    LightBakeSurface surface;
    surface.firstTriangle = scene.triangles.size();
    const Extent extent = addTriangles(one, one.uvs ? &surface.uvs : nullptr);
    surface.triangleCount = scene.triangles.size() - surface.firstTriangle;
    if (one.uvs && surface.triangleCount > 0 && extent.area > 0.0)
      addSurface(std::move(surface), extent, one);
  }
  placed.clear();
}

// Adds a model's triangles to the scene, and their lightmap coordinates to `uvs` when it has a lightmap
Engine::LightingBakeSetup::Extent Engine::LightingBakeSetup::addTriangles(const Placed &one,
                                                                          std::vector<glm::vec2> *uvs) {
  const glm::mat3 normals = glm::transpose(glm::inverse(glm::mat3(one.toWorld)));
  const MeshGeometry &geometry = *one.geometry;
  Extent extent;
  for (const Placed::Part &part : one.parts)
    for (uint32_t i = part.range.start; i + 2 < part.range.start + part.range.count; i += 3) {
      LightBakeScene::Triangle triangle;
      triangle.material = part.material;
      triangle.owner = one.entity;
      glm::vec2 uv[3];
      for (uint32_t corner = 0; corner < 3; ++corner) {
        const uint32_t index = geometry.indices[i + corner];
        const Vertex &vertex = geometry.vertices[index];
        triangle.position[corner] = glm::vec3(one.toWorld * glm::vec4(vertex.position, 1.0f));
        triangle.normal[corner] = glm::normalize(normals * vertex.normal);
        if (!std::isfinite(triangle.normal[corner].x))
          triangle.normal[corner] = glm::vec3(0.0f, 1.0f, 0.0f);
        if (uvs)
          uv[corner] = one.uvs->uvs[index];
      }
      scene.triangles.push_back(triangle);
      if (!uvs)
        continue;
      const double size = 0.5 * glm::length(glm::cross(triangle.position[1] - triangle.position[0],
                                                       triangle.position[2] - triangle.position[0]));
      const double uvSize =
          0.5 * std::abs((uv[1].x - uv[0].x) * (uv[2].y - uv[0].y) - (uv[2].x - uv[0].x) * (uv[1].y - uv[0].y));
      uvs->insert(uvs->end(), uv, uv + 3);
      if (uvSize > 1e-12) {
        extent.area += size;
        extent.wanted += size * std::sqrt(size / uvSize);
      }
    }
  return extent;
}

// A model that gets a lightmap: how many texels it takes, for placeOnPages
void Engine::LightingBakeSetup::addSurface(LightBakeSurface surface, const Extent &extent, const Placed &one) {
  Piece piece{surfaces.size(),
              static_cast<float>(extent.wanted / extent.area) * texelsPerUnit[one.map] * one.lightmapScale};
  for (const glm::vec2 &uv : surface.uvs)
    piece.most = glm::max(piece.most, uv);
  pieces.push_back(piece);

  LightmapData &data = bake.maps[one.map].data;
  const auto [slot, fresh] = meshesOf[one.map].try_emplace(one.mesh, static_cast<uint32_t>(data.meshes.size()));
  if (fresh)
    data.meshes.push_back({one.path, one.uvs});
  LightmapData::Surface entry;
  entry.mesh = slot->second;
  entry.place = one.transform; // (where it is on a page comes later)
  data.surfaces.push_back(entry);
  bake.rects.push_back({one.map, 0, 0, 0});
  surfaces.push_back(std::move(surface));
}

// The ground stops light and throws it back, but has no lightmap (it is lit by probes): some large triangles will do
void Engine::LightingBakeSetup::addTerrains() {
  engine.m_componentManager.forEachComponent<Terrain>([&](Entity entity, Terrain &ground) {
    const Transform *transform = engine.m_componentManager.tryGet<Transform>(entity);
    if (!transform || engine.has<Hidden>(entity) || !ground.data || !(ground.size > 0.0f))
      return;
    glm::vec3 color(0.0f);
    float paint = 0.0f;
    for (const glm::u8vec4 &weight : ground.data->weights)
      for (int layer = 0; layer < Terrain::kLayers; ++layer) {
        color += ground.layers[static_cast<size_t>(layer)].color * static_cast<float>(weight[layer] / 255.0);
        paint += weight[layer] / 255.0f;
      }
    LightBakeScene::Material material;
    material.albedo = toLinear(color / std::max(paint, 1.0f));
    const uint32_t which = static_cast<uint32_t>(scene.materials.size());
    scene.materials.push_back(material);
    const TerrainData &data = *ground.data;
    const int all = data.samples - 1, quads = std::min(all, 128), span = all / quads;
    // By their samples
    const auto pointAt = [&](int x, int z) {
      const float half = ground.size * 0.5f * (1.0f - 1e-5f);
      const glm::vec2 place = glm::vec2(transform->position.x, transform->position.z) +
                              (glm::vec2(x, z) / static_cast<float>(all) * 2.0f - 1.0f) * half;
      return glm::vec3(
          place.x,
          terrain::filledHeightAt(ground, transform->position, place.x, place.y).value_or(transform->position.y),
          place.y);
    };
    const auto corner = [&](int x, int z, LightBakeScene::Triangle &triangle, int at) {
      glm::vec3 point = pointAt(x, z);
      triangle.normal[at] = terrain::normalAt(ground, transform->position, point.x, point.z);
      // On the side of a large square, a small one's goes along it, or light would get in between the two
      const int inX = x % span, inZ = z % span;
      if ((inX == 0) != (inZ == 0)) {
        const glm::ivec2 from(x - inX, z - inZ), to = from + (inX != 0 ? glm::ivec2(span, 0) : glm::ivec2(0, span));
        point.y = glm::mix(pointAt(from.x, from.y).y, pointAt(to.x, to.y).y, static_cast<float>(inX + inZ) / span);
      }
      triangle.position[at] = point;
    };
    const auto square = [&](int x, int z, int wide) {
      for (int half = 0; half < 2; ++half) {
        if (wide == 1 && data.isHalfOpen(x, z, half == 0))
          continue;
        LightBakeScene::Triangle triangle;
        triangle.material = which;
        triangle.owner = entity;
        corner(x, z, triangle, 0);
        corner(x + half * wide, z + wide, triangle, 1);
        corner(x + wide, z + wide - half * wide, triangle, 2);
        scene.triangles.push_back(triangle);
      }
    };
    const auto anyHole = [&](int fromX, int fromZ) {
      if (!data.holes.empty())
        for (int z = fromZ; z <= fromZ + span; ++z)
          for (int x = fromX; x <= fromX + span; ++x)
            if (data.isHole(x, z))
              return true;
      return false;
    };
    for (int z = 0; z < all; z += span)
      for (int x = 0; x < all; x += span) {
        if (span == 1 || !anyHole(x, z)) {
          square(x, z, span);
          continue;
        }
        for (int inner = 0; inner < span * span; ++inner) // small ones around a hole, so that the light finds it
          square(x + inner % span, z + inner / span, 1);
      }
  });
}

// Where each surface goes on the pages of its lightmap. When they are too many for it, all get fewer texels.
void Engine::LightingBakeSetup::placeOnPages() {
  for (size_t which = 0; which < bake.maps.size() && !stop; ++which) {
    LightmapData &data = bake.maps[which].data;
    std::vector<Piece *> inOrder, own;
    for (Piece &piece : pieces)
      if (bake.rects[piece.surface].map == which)
        inOrder.push_back(&piece);
    if (inOrder.empty()) {
      LOG_W("[Lighting] The lightmap of entity %d has nothing to show: its scene has no static model",
            bake.maps[which].entity);
      bake.note = "a lightmap has nothing to show, for no model of its scene is static";
      continue;
    }
    float share = 1.0f;
    for (;; share *= 0.95f) {
      int largest = 1;
      bool smallest = true; // none can get any smaller
      for (Piece *piece : inOrder) {
        piece->size(share);
        smallest = smallest && piece->across <= static_cast<float>(kSmallestSurface);
        largest = std::max({largest, piece->width, piece->height});
      }
      own = inOrder;
      // The smallest page that takes everything, or several of 1024 or 2048
      for (int size : {64, 128, 256, 512, 1024, 2048}) {
        if (size < largest)
          continue;
        data.pageSize = size;
        data.pages = packPages(own, size);
        if (data.pages == 1 || (size == 1024 && data.pages <= 4))
          break;
      }
      if (data.pages <= LightmapData::kMaxPages || smallest)
        break;
    }
    if (data.pages > LightmapData::kMaxPages) {
      LOG_W("[Lighting] The lightmap of entity %d has too many models: split the scene into areas",
            bake.maps[which].entity);
      bake.note = "a lightmap was left out, for its scene has too many models";
      data.pages = 0;
      continue;
    }
    if (share < 1.0f) {
      char note[96];
      std::snprintf(note, sizeof(note), "it did not fit at %.3g texels per unit, so it has %.2g",
                    static_cast<double>(texelsPerUnit[which]), static_cast<double>(texelsPerUnit[which] * share));
      bake.note = note;
      LOG_W("[Lighting] The lightmap of entity %d: %s", bake.maps[which].entity, note);
    }
    size_t next = 0;
    const float size = static_cast<float>(data.pageSize);
    for (const Piece *piece : inOrder) {
      bake.rects[piece->surface] = {which, piece->page, piece->x, piece->y};
      LightmapData::Surface &entry = data.surfaces[next++];
      entry.page = piece->page;
      entry.offset = glm::vec2(piece->x + 1, piece->y + 1) / size;
      entry.scale = piece->across / size;
      LightBakeSurface &surface = surfaces[piece->surface];
      surface.width = piece->width;
      surface.height = piece->height;
      for (glm::vec2 &uv : surface.uvs)
        uv = uv * piece->across + 1.0f;
    }
  }
}

void Engine::LightingBakeSetup::addLights() {
  bool unbaked = false;
  const bool mapped =
      std::any_of(bake.maps.begin(), bake.maps.end(), [](const auto &map) { return map.data.pages > 0; });
  engine.m_componentManager.forEachComponent<Light>([&](Entity entity, Light &light) {
    if (light.mode == LightMode::Realtime ||
        (light.type == LightType::Directional && engine.m_entityManager.isAreaEntity(entity)))
      return;
    const Transform *transform = engine.m_componentManager.tryGet<Transform>(entity);
    LightBakeScene::Light out;
    out.type = static_cast<int>(light.type);
    out.position = lightWorldPosition(light, transform);
    out.direction = glm::normalize(lightWorldDirection(light, transform));
    out.color = toLinear(light.color) * std::max(light.intensity, 0.0f);
    out.range = light.range;
    out.cutOff = light.cutOff;
    out.outerCutOff = light.outerCutOff;
    out.baked = light.mode == LightMode::Baked && mapped;
    unbaked = unbaked || (light.mode == LightMode::Baked && !out.baked);
    out.owner = entity;
    if (const Parent *parent = engine.m_componentManager.tryGet<Parent>(entity); parent && !engine.has<Model>(entity))
      out.owner = parent->entity;
    if (!out.baked && mapped && (light.castShadows || light.type == LightType::Directional))
      shadowed.push_back(
          {scene.lights.size(), light.type == LightType::Directional ? 1e30f : light.intensity * light.range});
    LightmapData::BakedLight record;
    record.type = light.type;
    record.position = out.position;
    record.direction = out.direction;
    record.baked = out.baked;
    known.push_back(record);
    if (light.flicker != LightFlicker::None)
      flickering.push_back(scene.lights.size());
    scene.lights.push_back(out);
  });
  if (unbaked)
    LOG_W(
        "[Lighting] The open scenes have baked lights but no Lightmap (Add Entity > Effects): they stay real-time ones");
}

// Lights that reach the same places take different channels; one that finds all four taken has no baked shadows
void Engine::LightingBakeSetup::chooseShadowChannels() {
  std::stable_sort(shadowed.begin(), shadowed.end(),
                   [](const Shadowed &a, const Shadowed &b) { return a.weight > b.weight; });
  for (size_t i = 0; i < shadowed.size(); ++i) {
    LightBakeScene::Light &light = scene.lights[shadowed[i].light];
    bool taken[4] = {};
    for (size_t j = 0; j < i; ++j) {
      const LightBakeScene::Light &other = scene.lights[shadowed[j].light];
      if (other.channel >= 0 && (other.type == 0 || light.type == 0 ||
                                 glm::length(other.position - light.position) < other.range + light.range))
        taken[other.channel] = true;
    }
    for (int channel = 0; channel < 4 && light.channel < 0; ++channel)
      if (!taken[channel])
        light.channel = channel;
    known[shadowed[i].light].channel = light.channel;
    channels = std::max(channels, light.channel + 1);
  }
}

// The lights that flicker: the strongest choose first, each the slot where it is least in the way of the others
void Engine::LightingBakeSetup::chooseFlickerSlots() {
  std::stable_sort(flickering.begin(), flickering.end(), [&](size_t a, size_t b) {
    auto weight = [&](size_t i) {
      const LightBakeScene::Light &light = scene.lights[i];
      return light.type == 0 ? 1e30f : std::max(light.color.x, std::max(light.color.y, light.color.z)) * light.range;
    };
    return weight(a) > weight(b);
  });
  if (flickering.size() > static_cast<size_t>(LightBakeScene::kMaxFlickers)) {
    LOG_W("[Lighting] More than %d baked or mixed lights flicker: the light the others bounce stays steady",
          LightBakeScene::kMaxFlickers);
    flickering.resize(static_cast<size_t>(LightBakeScene::kMaxFlickers));
  }
  for (size_t i = 0; i < flickering.size(); ++i) {
    LightBakeScene::Light &light = scene.lights[flickering[i]];
    float inTheWay[4] = {};
    for (size_t j = 0; j < i; ++j) {
      const LightBakeScene::Light &other = scene.lights[flickering[j]];
      const float reach = std::max(other.range + light.range, 1e-3f);
      const float overlap = other.type == 0 || light.type == 0
                                ? 1.0f
                                : std::max(1.0f - glm::length(other.position - light.position) / reach, 0.0f);
      inTheWay[other.flickerSlot] += overlap * overlap;
    }
    light.flicker = known[flickering[i]].flicker = static_cast<int>(i);
    light.flickerSlot =
        static_cast<int>(std::min_element(std::begin(inTheWay), std::end(inTheWay)) - std::begin(inTheWay));
    flickerLayers = std::max(flickerLayers, light.flickerSlot + 1);
  }
}

void Engine::LightingBakeSetup::finishMaps() {
  for (LightingBake::Map &map : bake.maps) {
    map.data.lights = known;
    map.data.layersPerPage = (channels > 2 ? 3 : 2) + flickerLayers;
    map.data.flickerLayers = flickerLayers;
  }
  bake.lights.assign(known.begin(), known.end());
  bool moving = false;
  engine.m_componentManager.forEachComponent<Model>(
      [&](Entity entity, Model &) { moving = moving || !engine.editing().isStaticModel(entity); });
  if (bake.volumes.empty() && moving &&
      std::any_of(known.begin(), known.end(), [](const LightmapData::BakedLight &light) { return light.baked; }))
    LOG_W("[Lighting] There is no Light Probe Volume: what is not static gets nothing from the baked lights");
}

EngineEditing::LightingBakeNeeds EngineEditing::lightingBakeNeeds() {
  LightingBakeNeeds has;
  const auto count = [&](int &what) {
    return [&](Entity entity, auto &) { what += m_engine.has<Hidden>(entity) ? 0 : 1; };
  };
  ComponentManager &components = m_engine.m_componentManager;
  components.forEachComponent<Lightmap>(count(has.lightmaps));
  components.forEachComponent<LightProbeVolume>(count(has.volumes));
  components.forEachComponent<Model>(
      [&](Entity entity, Model &) { has.models += !m_engine.has<Hidden>(entity) && isStaticModel(entity) ? 1 : 0; });
  components.forEachComponent<Light>([&](Entity, Light &light) {
    ++has.lights;
    has.mixedLights += light.mode == LightMode::Mixed ? 1 : 0;
    has.bakedLights += light.mode == LightMode::Baked ? 1 : 0;
  });
  return has;
}

bool EngineEditing::startLightingBake() {
  if (m_engine.m_lightingBake)
    return true;
  if (isTesting()) {
    LOG_W("[Lighting] Not baking while the game is testing in the editor: stop it first");
    return false;
  }
  auto bake = std::make_shared<Engine::LightingBake>();
  bake->start = std::chrono::steady_clock::now();
  bake->setup = std::make_unique<Engine::LightingBakeSetup>(m_engine, *bake);
  if (!bake->setup->findTargets())
    return false;
  m_engine.m_lightingBake = std::move(bake);
  return true;
}

int Engine::finishLightingBake() {
  const std::shared_ptr<LightingBake> bake = std::move(m_lightingBake);
  m_lightingBake.reset();
  bake->baker->wait();
  auto &renderSystem = m_systemManager.getSystem<RenderSystem>();
  const bool undoable = m_editing.m_playMode == EngineEditing::PlayMode::Editing && !m_editing.hasOpenCheckpoint();
  if (undoable)
    m_editing.beginCheckpoint();
  int written = 0, points = 0, texels = 0;
  auto keep = [&](std::string &bakedPath, const std::string &path) {
    ++written;
    if (bakedPath != path) {
      bakedPath = path;
      m_editing.contentsChanged();
    }
  };
  // The lightmaps first: the volumes hold the light of the lights they take off the frame, so without them it would
  // count twice
  bool failed = false;
  for (size_t which = 0; which < bake->maps.size(); ++which) {
    LightingBake::Map &map = bake->maps[which];
    LightmapData &data = map.data;
    if (data.pages == 0) { // nothing to show: an older bake's would stand for lights this one left out
      std::string &bakedPath = m_componentManager.get<Lightmap>(map.entity).bakedPath;
      m_editing.m_dirtyValid = m_editing.m_dirtyValid && bakedPath.empty();
      bakedPath.clear();
      continue;
    }
    data.texels.assign(data.layerTexels() * data.pages * data.layersPerPage, 0);
    auto half = [](float value) { return glm::packHalf1x16(glm::clamp(value, -65000.0f, 65000.0f)); };
    for (size_t i = 0; i < bake->rects.size(); ++i) {
      const LightingBake::Rect &rect = bake->rects[i];
      if (rect.map != which)
        continue;
      const std::vector<LightBakeTexel> &found = bake->baker->texels(i);
      const int width = bake->baker->width(i);
      texels += static_cast<int>(found.size());
      for (size_t t = 0; t < found.size(); ++t) {
        const int x = rect.x + static_cast<int>(t) % width, y = rect.y + static_cast<int>(t) / width;
        const size_t at = (static_cast<size_t>(y) * data.pageSize + x) * 4;
        uint16_t *layer = &data.texels[data.layerTexels() * rect.page * data.layersPerPage + at];
        const LightBakeTexel &texel = found[t];
        for (int k = 0; k < 3; ++k) {
          layer[k] = half(texel.light[k]);
          layer[data.layerTexels() + k] = half(texel.direction[k]);
        }
        layer[3] = half(texel.mask[0]);
        layer[data.layerTexels() + 3] = half(texel.mask[1]);
        for (int slot = 0; slot < data.flickerLayers; ++slot) {
          const LightBakeFlickers &flickers = bake->baker->flickers(i)[t];
          uint16_t *own = layer + data.layerTexels() * (data.layersPerPage - data.flickerLayers + slot);
          for (int k = 0; k < 3; ++k)
            own[k] = half(flickers.light[slot][k]);
          own[3] = half(flickers.which[slot]);
        }
        if (data.layersPerPage - data.flickerLayers > 2) {
          layer[data.layerTexels() * 2] = half(texel.mask[2]);
          layer[data.layerTexels() * 2 + 1] = half(texel.mask[3]);
        }
      }
    }
    Lightmap &component = m_componentManager.get<Lightmap>(map.entity);
    const std::string path = lightingFile(map.entity, component.bakedPath, ".lightmap");
    if (!writeLightmapFile(EngineConfig::resolveAsset(path), data)) {
      LOG_E("[Lighting] Cannot write %s", EngineConfig::resolveAsset(path).c_str());
      failed = true;
      continue;
    }
    LOG_I("[Lighting] %s: %d page(s) of %d x %d, %.1f MB", path.c_str(), data.pages, data.pageSize, data.pageSize,
          static_cast<double>(data.texels.size() * sizeof(uint16_t)) / (1024.0 * 1024.0));
    keep(component.bakedPath, path);
    renderSystem.lightmaps().setData(map.entity, std::move(data), component.bakedPath);
  }
  const bool mapsFailed = failed;
  for (size_t i = 0; i < bake->volumes.size() && !mapsFailed; ++i) {
    LightingBake::Volume &volume = bake->volumes[i];
    LightProbeVolume &component = m_componentManager.get<LightProbeVolume>(volume.entity);
    volume.data.points = bake->baker->points(i);
    for (const LightBakeGridFlicker &flicker : bake->baker->gridFlickers(i))
      volume.data.flickers.push_back({bake->lights[flicker.light], flicker.color, flicker.values});
    points += static_cast<int>(volume.data.points.size());
    const std::string path = lightingFile(volume.entity, component.bakedPath, ".lightprobes");
    if (!writeLightProbeFile(EngineConfig::resolveAsset(path), volume.data)) {
      LOG_E("[Lighting] Cannot write %s", EngineConfig::resolveAsset(path).c_str());
      failed = true; // the other volumes are still written
      continue;
    }
    keep(component.bakedPath, path);
    renderSystem.lightProbes().setData(volume.entity, std::move(volume.data), component.bakedPath);
  }
  renderSystem.lightProbes().update(m_componentManager);
  renderSystem.lightmaps().update(m_componentManager, m_systemManager.getSystem<ResourceSystem>());
  if (undoable)
    m_editing.endCheckpoint();
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - bake->start).count();
  LOG_I("[Lighting] Baked %d texels and %d light probes in %.1f s", texels, points, seconds);
  char took[64];
  std::snprintf(took, sizeof(took), "Lighting baked in %.1f s: save the scene to keep it", seconds);
  const std::string message = took + (bake->note.empty() ? "" : " (" + bake->note + ")");
  m_editing.m_bakeReport = failed
                               ? EngineEditing::BakeReport{"The baked lighting could not be written: see the log", true}
                               : EngineEditing::BakeReport{message, false};
  return written;
}

int Engine::bakeLighting() {
  m_editing.cancelLightingBake();
  if (!m_editing.startLightingBake())
    return 0;
  m_lightingBake->setup->step(0.0, true);
  return finishLightingBake();
}

void EngineEditing::cancelLightingBake() { m_engine.m_lightingBake.reset(); }

float EngineEditing::lightingBakeProgress() const {
  const auto &bake = m_engine.m_lightingBake;
  return !bake ? -1.0f : bake->baker ? bake->baker->progress() : 0.0f;
}

std::string EngineEditing::lightingBakeStage() const {
  const auto &bake = m_engine.m_lightingBake;
  if (!bake)
    return "";
  if (!bake->baker)
    return bake->setup->doing();
  return bake->baker->tracing() ? "Following the light" : "Getting ready to follow the light";
}

void Engine::updateLightingBake() {
  if (!m_lightingBake)
    return;
  bool gone = m_editing.isTesting();
  for (const LightingBake::Volume &volume : m_lightingBake->volumes)
    gone = gone || !m_entityManager.isAlive(volume.entity) || !has<LightProbeVolume>(volume.entity);
  for (const LightingBake::Map &map : m_lightingBake->maps)
    gone = gone || !m_entityManager.isAlive(map.entity) || !has<Lightmap>(map.entity);
  if (gone) {
    LOG_W("[Lighting] The bake was stopped: %s",
          m_editing.isTesting() ? "the game started" : "what it was for is gone");
    m_editing.cancelLightingBake();
    m_editing.m_bakeReport = EngineEditing::BakeReport{"The lighting bake was stopped", true};
  } else if (!m_lightingBake->baker) {
    if (m_lightingBake->setup->step(8.0, false))
      m_lightingBake->setup.reset();
  } else if (m_lightingBake->baker->done()) {
    finishLightingBake();
  }
}

int Engine::clearLighting() {
  if (m_editing.isTesting()) {
    LOG_W("[Lighting] Not while the game is testing in the editor: stop it first");
    return 0;
  }
  m_editing.cancelLightingBake();
  const bool undoable = m_editing.m_playMode == EngineEditing::PlayMode::Editing && !m_editing.hasOpenCheckpoint();
  if (undoable)
    m_editing.beginCheckpoint();
  int cleared = 0;
  auto clear = [&](std::string &bakedPath) {
    if (bakedPath.empty())
      return;
    bakedPath.clear(); // the file stays, for undo
    m_editing.contentsChanged();
    ++cleared;
  };
  m_componentManager.forEachComponent<LightProbeVolume>(
      [&](Entity, LightProbeVolume &volume) { clear(volume.bakedPath); });
  m_componentManager.forEachComponent<Lightmap>([&](Entity, Lightmap &lightmap) { clear(lightmap.bakedPath); });
  auto &renderSystem = m_systemManager.getSystem<RenderSystem>();
  renderSystem.lightProbes().update(m_componentManager);
  renderSystem.lightmaps().update(m_componentManager, m_systemManager.getSystem<ResourceSystem>());
  if (undoable)
    m_editing.endCheckpoint();
  return cleared;
}

bool Engine::isLightingStale(Entity entity) {
  if (!m_entityManager.isAlive(entity))
    return false;
  auto &renderSystem = m_systemManager.getSystem<RenderSystem>();
  if (has<LightProbeVolume>(entity) && has<Transform>(entity)) {
    renderSystem.lightProbes().update(m_componentManager);
    const LightProbeData *data = renderSystem.lightProbes().data(entity);
    if (data && data->hash != lightVolumeHash(entity))
      return true;
  }
  if (has<Lightmap>(entity)) {
    const LightmapData *data = renderSystem.lightmaps().data(entity);
    if (data && data->hash != lightmapHash(entity))
      return true;
  }
  return false;
}

const char *EngineEditing::whatMoves(Entity entity) {
  if (m_engine.m_entityManager.isRuntime(entity))
    return "the game created it";
  ComponentManager &components = m_engine.m_componentManager;
  for (int depth = 0; entity != -1 && depth < 1000; ++depth) {
    const RigidBody *body = components.tryGet<RigidBody>(entity);
    if (body && body->type != BodyType::Static)
      return "a body that moves";
    if (components.has<Animator>(entity) || components.has<AnimationStateMachine>(entity))
      return "an animation";
    if (components.has<CharacterController>(entity) || components.has<NavAgent>(entity))
      return "a character";
    if (components.has<Script>(entity))
      return "a script";
    if (components.has<Joint>(entity))
      return "a joint";
    const Parent *parent = components.tryGet<Parent>(entity);
    entity = parent ? parent->entity : Entity(-1);
  }
  return nullptr;
}

bool EngineEditing::isStaticModel(Entity entity) {
  const Model *model = m_engine.m_componentManager.tryGet<Model>(entity);
  if (!model || model->staticMode != StaticMode::Auto)
    return model && model->staticMode == StaticMode::Yes;
  return !whatMoves(entity);
}

std::vector<EngineEditing::LightModeSuggestion> EngineEditing::suggestLightModes() {
  constexpr float kSmallRange = 10.0f; // a light that reaches further is one whose highlights are missed
  ComponentManager &components = m_engine.m_componentManager;
  std::vector<std::pair<glm::vec3, glm::vec3>> volumes; // center, half of the size
  components.forEachComponent<LightProbeVolume>([&](Entity entity, LightProbeVolume &volume) {
    const Transform *transform = components.tryGet<Transform>(entity);
    if (transform && !m_engine.has<Hidden>(entity))
      volumes.emplace_back(transform->position, volume.size * 0.5f);
  });
  std::vector<LightModeSuggestion> all;
  components.forEachComponent<Light>([&](Entity entity, Light &light) {
    const auto suggest = [&](LightMode mode, std::string why) { all.push_back({entity, mode, std::move(why)}); };
    const char *mover = whatMoves(entity);
    int depth = 0;
    for (Entity each = entity; !mover && each != -1 && depth < 1000;
         ++depth) { // its actions may be the game's own code
      mover = components.has<Behavior>(each) ? "a behavior tree" : nullptr;
      const Parent *parent = components.tryGet<Parent>(each);
      each = parent ? parent->entity : Entity(-1);
    }
    if (mover)
      return suggest(LightMode::Realtime, std::string("It may move or change: ") + mover);
    if (light.type == LightType::Directional)
      return suggest(LightMode::Mixed, "A sun: its shadows stay real time");
    if (light.flicker != LightFlicker::None)
      return suggest(LightMode::Mixed, "It flickers: what it bounces follows it");
    if (light.castShadows)
      return suggest(LightMode::Mixed, "It casts shadows of what moves");
    if (!(light.range <= kSmallRange))
      return suggest(LightMode::Mixed, "It reaches far: it keeps its highlights");
    const glm::vec3 position = lightWorldPosition(light, components.tryGet<Transform>(entity));
    if (std::none_of(volumes.begin(), volumes.end(), [&](const auto &box) {
          return glm::all(glm::lessThanEqual(glm::abs(position - box.first), box.second));
        }))
      return suggest(LightMode::Mixed, "No Light Probe Volume there: what moves would get no light if Baked");
    suggest(LightMode::Baked, "Small, still and without shadows: it costs nothing in the frame");
  });
  std::sort(all.begin(), all.end(), [](const auto &a, const auto &b) { return a.entity < b.entity; });
  return all;
}

int EngineEditing::setAllLightModes(LightMode mode) {
  std::vector<std::pair<Entity, LightMode>> modes;
  m_engine.m_componentManager.forEachComponent<Light>(
      [&](Entity entity, Light &) { modes.emplace_back(entity, mode); });
  return setLightModes(modes);
}

int EngineEditing::setLightModes(const std::vector<std::pair<Entity, LightMode>> &modes) {
  std::vector<std::pair<Entity, LightMode>> others;
  for (const auto &[entity, mode] : modes) {
    const Light *light = m_engine.m_componentManager.tryGet<Light>(entity);
    if (light && light->mode != mode)
      others.emplace_back(entity, mode);
  }
  if (others.empty())
    return 0;
  const bool undoable = m_playMode == EngineEditing::PlayMode::Editing && !hasOpenCheckpoint();
  if (undoable)
    beginCheckpoint();
  for (const auto &[entity, mode] : others)
    m_engine.m_componentManager.get<Light>(entity).mode = mode;
  m_dirtyValid = false;
  if (undoable)
    endCheckpoint();
  return static_cast<int>(others.size());
}
