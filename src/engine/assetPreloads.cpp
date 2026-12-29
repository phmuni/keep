#include "engine/assetPreloads.h"

#include "foundation/config.h"
#include "foundation/guarded.h"
#include "foundation/logger.h"
#include "systems/render/materialFile.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/sceneSerializer.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <nlohmann/json.hpp>
#include <unordered_set>

std::string AssetPreloads::extensionOf(const std::string &path) {
  std::string extension = path.substr(PathUtils::stripExtension(path).size());
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

bool AssetPreloads::add(ResourceSystem &resources, const std::string &path) {
  const std::string file = EngineConfig::resolveAsset(path);
  if (!PathUtils::isFile(file)) {
    LOG_W("[Preload] %s is not there", path.c_str());
    return false;
  }
  const std::string extension = extensionOf(file);
  const auto is = [&extension](std::initializer_list<const char *> those) {
    return std::find(those.begin(), those.end(), extension) != those.end();
  };
  if (is({".json"})) {
    m_reads.push_back(
        {std::async(std::launch::async,
                    [path] { return Guarded::read("what " + path + " needs", [&] { return readJson(path); }); }),
         ++m_asked});
  } else if (is({".obj", ".gltf", ".glb"})) {
    want(resources, {{file}, {}, {}, {}}, ++m_asked);
  } else if (is({".png", ".jpg", ".jpeg", ".tga", ".bmp"})) {
    want(resources, {{}, {}, {}, {{file, TextureKind::Color}}}, ++m_asked);
  } else {
    LOG_W("[Preload] %s is not a model, an image, a sound, a material, a prefab or a scene", path.c_str());
    return false;
  }
  return true;
}

AssetPreloads::Found AssetPreloads::readJson(const std::string &path) {
  Found found;
  std::vector<std::string> files = {path}; // and the prefabs in them
  std::unordered_set<std::string> seen;
  for (size_t next = 0; next < files.size(); ++next) {
    const std::string file = files[next];
    if (!seen.insert(EngineConfig::resolveAsset(file)).second)
      continue;
    std::ifstream in(EngineConfig::resolveAsset(file));
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    if (!json.is_object()) {
      LOG_W("[Preload] Cannot read %s", file.c_str());
      continue;
    }
    const auto entities = json.find("entities");
    if (entities == json.end()) {
      const auto textures = MaterialFile::texturesOf(json);
      found.textures.insert(found.textures.end(), textures.begin(), textures.end());
      found.materials.push_back(file);
      continue;
    }
    const SceneSerializer::Needs needs = SceneSerializer::needsOf(json);
    found.models.insert(found.models.end(), needs.models.begin(), needs.models.end());
    found.textures.insert(found.textures.end(), needs.textures.begin(), needs.textures.end());
    for (const auto &[material, textures] : needs.materials) {
      found.textures.insert(found.textures.end(), textures.begin(), textures.end());
      found.materials.push_back(material);
    }
    if (!entities->is_array())
      continue;
    for (const nlohmann::json &entity : *entities) {
      const auto components = entity.is_object() ? entity.find("components") : entity.end();
      if (!entity.is_object() || components == entity.end() || !components->is_object())
        continue;
      const auto named = [&](const char *component, const char *field) -> std::string {
        const auto values = components->find(component);
        if (values == components->end() || !values->is_object())
          return {};
        const auto value = values->find(field);
        return value != values->end() && value->is_string() ? value->get<std::string>() : std::string();
      };
      if (std::string prefab = named("PrefabInstance", "path"); !prefab.empty())
        files.push_back(std::move(prefab));
      if (std::string sound = named("AudioSource", "path"); !sound.empty())
        found.sounds.push_back(std::move(sound));
      if (const std::string decal = named("Decal", "texture"); !decal.empty())
        found.textures.emplace_back(EngineConfig::resolveAsset(decal), TextureKind::Color);
      if (const std::string decal = named("Decal", "normalMap"); !decal.empty())
        found.textures.emplace_back(EngineConfig::resolveAsset(decal), TextureKind::Normal);
    }
  }
  return found;
}

void AssetPreloads::want(ResourceSystem &resources, const Found &found, uint64_t asked) {
  m_sounds.insert(m_sounds.end(), found.sounds.begin(), found.sounds.end());
  const auto wanted = [this, asked](Item item) {
    item.asked = asked;
    if (std::none_of(m_items.begin(), m_items.end(), [&item](const Item &each) {
          return each.kind == item.kind && each.texture == item.texture && each.path == item.path;
        }))
      m_items.push_back(std::move(item));
  };
  std::vector<ResourceSystem::TextureRequest> textures;
  for (const auto &[path, kind] : found.textures) {
    resources.keepTexture(path, kind);
    textures.push_back({path, kind});
    wanted({Item::Kind::Texture, path, kind});
  }
  resources.preloadTextures(textures);
  for (const std::string &path : found.models) {
    resources.keepModel(path);
    resources.preloadModel(path);
    wanted({Item::Kind::Model, path});
  }
  for (const std::string &path : found.materials) {
    resources.keepMaterialFile(path);
    wanted({Item::Kind::Material, path});
  }
}

bool AssetPreloads::pending(uint64_t asked) const {
  return std::any_of(m_reads.begin(), m_reads.end(), [asked](const Read &read) { return read.asked <= asked; }) ||
         std::any_of(m_items.begin(), m_items.end(),
                     [asked](const Item &item) { return !item.done && item.asked <= asked; });
}

bool AssetPreloads::update(ResourceSystem &resources, bool wait, double budgetMs) {
  if (!active())
    return false;
  for (size_t i = 0; i < m_reads.size();) {
    if (!wait && m_reads[i].found.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      ++i;
      continue;
    }
    const Found found = m_reads[i].found.get();
    const uint64_t asked = m_reads[i].asked;
    m_reads.erase(m_reads.begin() + static_cast<std::ptrdiff_t>(i));
    want(resources, found, asked);
  }

  const uint64_t started = SDL_GetTicksNS();
  const auto spent = [&] { return !wait && static_cast<double>(SDL_GetTicksNS() - started) / 1e6 >= budgetMs; };
  bool texturesDone = true;
  // A material finds its textures loaded: it goes after them
  for (const bool materials : {false, true}) {
    for (Item &item : m_items) {
      if (item.done || (item.kind == Item::Kind::Material) != materials)
        continue;
      if (item.kind == Item::Kind::Texture) {
        if (!wait && resources.isTexturePending(item.path)) {
          texturesDone = false;
          continue;
        }
        resources.loadTexture(item.path, item.texture);
      } else if (item.kind == Item::Kind::Model) {
        if (!wait && resources.isModelPending(item.path))
          continue;
        resources.loadModel(item.path); // with its materials
      } else {
        if (!texturesDone)
          return false;
        resources.loadMaterialFile(item.path);
      }
      item.done = true;
      ++m_done;
      m_progress = std::max(m_progress, static_cast<float>(done()) / static_cast<float>(total()));
      if (spent())
        return false; // (the last one is found done in the next frame)
    }
  }
  if (m_done < m_items.size() || !m_reads.empty())
    return false;
  std::vector<std::string> sounds = takeSounds();
  clear();
  m_sounds = std::move(sounds);
  return true;
}

void AssetPreloads::clear() {
  m_reads.clear();
  m_items.clear();
  m_sounds.clear();
  m_done = 0;
  m_progress = 0.0f;
  m_showsScreen = false;
}
