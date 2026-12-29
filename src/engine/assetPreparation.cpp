#include "engine/assetPreparation.h"

#include "engine/project.h"
#include "foundation/fileCache.h"
#include "foundation/logger.h"
#include "rendering/resources/material.h"
#include "rendering/resources/mesh.h"
#include "systems/render/materialFile.h"
#include "systems/scene/sceneSerializer.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <nlohmann/json.hpp>
#include <vector>

namespace fs = std::filesystem;

namespace {
std::string lowerExtension(const fs::path &path) {
  std::string extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

// The files under `folder`, in order; hidden ones are not exported
std::vector<fs::path> filesIn(const std::string &folder) {
  std::vector<fs::path> files;
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::recursive_directory_iterator();
       it.increment(error)) {
    std::error_code of;
    if (it->path().filename().native()[0] == '.') {
      if (it->is_directory(of))
        it.disable_recursion_pending();
    } else if (it->is_regular_file(of)) {
      files.push_back(it->path());
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}
} // namespace

PreparedAssets prepareAssets(const std::string &projectFolder, const std::string &outputFolder) {
  PreparedAssets prepared;
  ProjectFile project;
  std::string error;
  if (!project.read(projectFolder + "/project.json", error)) {
    LOG_E("[Prepare] %s", error.c_str());
    return prepared;
  }
  prepared.ok = true;
  if (project.lodLevels)
    Mesh::setLodLevels(*project.lodLevels);
  EngineConfig::assetsOverlay() = PathUtils::normalizeSeparators(projectFolder + "/assets");
  FileCache::preparedFolder() = PathUtils::normalizeSeparators(outputFolder);
  FileCache::preparing() = true;

  std::map<std::string, std::pair<std::string, TextureKind>> textures; // by textureKey()
  const auto want = [&textures](const SceneSerializer::Needs::Textures &named) {
    for (const auto &[path, kind] : named)
      textures.emplace(textureKey(path, kind), std::make_pair(path, kind));
  };
  const auto prepare = [&](const fs::path &file) {
    const std::string extension = lowerExtension(file);
    if (extension == ".obj" || extension == ".gltf" || extension == ".glb") {
      Mesh::parse(file.string()); // with its textures; one that cannot be read says so
      ++prepared.models;
    } else if (extension == ".json") {
      std::ifstream in(file);
      const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
      const SceneSerializer::Needs needs = SceneSerializer::needsOf(json); // (of a scene or a prefab)
      want(needs.textures);
      for (const auto &[material, named] : needs.materials)
        want(named);
      want(MaterialFile::texturesOf(json));
    }
  };
  for (const fs::path &file : filesIn(EngineConfig::assetsOverlay())) {
    try {
      prepare(file);
    } catch (const std::exception &exception) { // on Windows, a name its code page has no letters for
      LOG_W("[Prepare] A file in %s is left as it is: %s", file.parent_path().filename().u8string().c_str(),
            exception.what());
    }
  }

  // A few at a time: each is whole in memory while it is compressed
  std::vector<std::pair<std::string, TextureKind>> jobs;
  for (const auto &[key, texture] : textures)
    jobs.push_back(texture);
  std::atomic<size_t> next{0};
  std::vector<std::future<void>> readers;
  for (int i = 0; i < 4; ++i)
    readers.push_back(std::async(std::launch::async, [&] {
      for (size_t each = next++; each < jobs.size(); each = next++)
        Material::decodeTexture(jobs[each].first, jobs[each].second);
    }));
  for (std::future<void> &reader : readers)
    reader.get();
  prepared.textures = static_cast<int>(jobs.size());

  FileCache::preparing() = false;
  EngineConfig::assetsOverlay().clear();
  return prepared;
}
