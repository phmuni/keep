// The assets that an exported game comes with already converted (engine/assetPreparation.h).

#include "engine/assetPreparation.h"
#include "engine/engine.h"
#include "foundation/fileCache.h"
#include "rendering/resources/material.h"
#include "rendering/resources/mesh.h"
#include "testing.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

namespace fs = std::filesystem;

namespace {
size_t filesIn(const std::string &folder) {
  std::error_code error;
  size_t count = 0;
  for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator(); it.increment(error))
    ++count;
  return count;
}

// Where the game's assets and their prepared entries are, and back to what it was
struct Exported {
  std::string folderBefore = FileCache::preparedFolder(), overlayBefore = EngineConfig::assetsOverlay();
  Exported(const std::string &assets, const std::string &prepared) {
    EngineConfig::assetsOverlay() = assets;
    FileCache::preparedFolder() = prepared;
  }
  ~Exported() {
    EngineConfig::assetsOverlay() = overlayBefore;
    FileCache::preparedFolder() = folderBefore;
  }
};
} // namespace

TEST_CASE(assets_prepared_for_an_export_hold_on_another_computer) {
  const std::string root = testing::tempDir("prepared_assets"), project = root + "/project", game = root + "/game";
  fs::remove_all(project);
  fs::remove_all(game);
  fs::create_directories(project + "/assets/models/.hidden");
  fs::create_directories(project + "/assets/scenes");
  const std::string fixtures = EngineConfig::resolvePath("../tests/fixtures/pbr/");
  fs::copy_file(fixtures + "pbr_inside.gltf", project + "/assets/models/inside.gltf");
  fs::copy_file(fixtures + "pbr_inside.gltf", project + "/assets/models/.hidden/no.gltf");
  fs::copy_file(fixtures + "orm.png", project + "/assets/wall.png");
  fs::copy_file(fixtures + "orm.png", project + "/assets/floor.png");
  fs::copy_file(fixtures + "orm.png", project + "/assets/smoke.png");
  std::ofstream(project + "/project.json") << "{\"name\": \"Test\"}";
  std::ofstream(project + "/assets/broken.json") << "{";
  std::ofstream(project + "/assets/wall.mat.json")
      << R"({"format": "keep-material", "textures": {"diffuse": "wall.png", "metallicRoughness": "wall.png"}})";
  std::ofstream(project + "/assets/smoke.json") // a prefab
      << R"({"entities": [{"name": "S", "components": {"ParticleEmitter": {"texture": "smoke.png"}}}]})";
  std::ofstream(project + "/assets/scenes/a.json") << R"({"entities": [{"name": "A", "components": {"Model": {
      "path": "models/inside.gltf", "parts": [{"part": 0, "textures": {"diffuse": "floor.png"}}]}}}]})";

  const std::string folder = FileCache::preparedFolder();
  const PreparedAssets prepared = prepareAssets(project, game + "/prepared");
  FileCache::preparedFolder() = folder;
  CHECK(prepared.ok && !FileCache::preparing() && EngineConfig::assetsOverlay().empty());
  CHECK_EQ(prepared.models, 1);
  CHECK_EQ(prepared.textures, 4); // the wall twice: colors, and roughness with metal
  CHECK_EQ(filesIn(game + "/prepared/meshes"), size_t(1));
  CHECK_EQ(filesIn(game + "/prepared/textures"), size_t(6)); // with the two of the model's image

  // Somewhere else, and with other times, as an archive leaves them: the cache has nothing of these files
  fs::copy(project + "/assets", game + "/assets", fs::copy_options::recursive);
  const std::string model = game + "/assets/models/inside.gltf", wall = game + "/assets/wall.png";
  for (const std::string &file : {model, wall})
    fs::last_write_time(file, fs::last_write_time(file) - std::chrono::hours(48));
  const auto cached = [&wall] {
    return fs::exists(FileCache::entryPath("textures", FileCache::canonicalKey(wall), ".tex"));
  };
  {
    const Exported there(game + "/assets", game + "/prepared");
    const MeshData data = Mesh::parse(model);
    CHECK(data.loaded && data.fromCache);
    CHECK(data.images.size() == 2 && !data.images[0].empty() && !data.images[1].empty());
    CHECK(Material::decodeTexture(wall, TextureKind::Color).compressed());
    CHECK(!cached()); // it was not converted

    // A file its materials are in came, or went
    std::ofstream(game + "/assets/models/inside.mtl") << "#";
    CHECK(!Mesh::parse(model).fromCache);
    fs::remove(game + "/assets/models/inside.mtl");
    fs::remove(FileCache::entryPath("meshes", FileCache::canonicalKey(model), ".mesh"));
    CHECK(Mesh::parse(model).fromCache);

    // Another file in its place is converted, and what was made of it goes before what was prepared
    std::ofstream(model, std::ios::app) << "\n";
    CHECK(!Mesh::parse(model).fromCache);
    CHECK(Mesh::parse(model).fromCache);
  }
  // One cut short is made again from the source
  for (const auto &entry : fs::directory_iterator(game + "/prepared/textures"))
    fs::resize_file(entry.path(), fs::file_size(entry.path()) / 2);
  {
    const Exported there(game + "/assets", game + "/prepared");
    CHECK(Material::decodeTexture(wall, TextureKind::Color).compressed());
    CHECK(cached());
  }
  fs::remove(FileCache::entryPath("textures", FileCache::canonicalKey(wall), ".tex"));
  // Without them, as before
  const Exported there(game + "/assets", game + "/none");
  CHECK(Material::decodeTexture(wall, TextureKind::Color).compressed());
  CHECK(cached());
}

// Its images are not in the texture cache as the model's, which had the whole model read again every time
TEST_CASE(a_model_with_images_in_files_of_their_own_is_cached) {
  const std::string folder = testing::tempDir("separate_images");
  const std::string fixtures = EngineConfig::resolvePath("../tests/fixtures/pbr/"), model = folder + "/pbr.gltf";
  for (const char *file : {"pbr.gltf", "orm.png"})
    fs::copy_file(fixtures + file, folder + "/" + file, fs::copy_options::overwrite_existing);
  const MeshData first = Mesh::parse(model), second = Mesh::parse(model);
  CHECK(first.loaded && !first.fromCache);
  CHECK(second.loaded && second.fromCache);
  CHECK_EQ(second.images.size(), first.images.size());
  CHECK(!second.images.empty() && second.images[0].empty());
  CHECK_EQ(second.materials.size(), first.materials.size());
  CHECK(std::any_of(second.materials.begin(), second.materials.end(),
                    [](const MtlMaterialData &material) { return !material.metallicRoughnessTexPath.empty(); }));
  for (size_t i = 0; i < first.materials.size(); ++i) {
    CHECK_EQ(second.materials[i].metallicRoughnessTexPath, first.materials[i].metallicRoughnessTexPath);
    CHECK_EQ(second.materials[i].metallicRoughnessImage, first.materials[i].metallicRoughnessImage);
  }
}

TEST_CASE(assets_of_no_project_are_not_prepared) {
  const std::string folder = FileCache::preparedFolder();
  CHECK(!prepareAssets(testing::tempDir("prepared_none") + "/nothing", testing::tempDir("prepared_none")).ok);
  CHECK(!FileCache::preparing());
  CHECK_EQ(FileCache::preparedFolder(), folder);
}
