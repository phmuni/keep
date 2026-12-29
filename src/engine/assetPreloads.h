#pragma once
// What a game asks for ahead of time (Engine::preload): files are read and converted on worker threads, and then put on
// the GPU a little per frame, with their materials made and their shaders compiled, so using them later costs a frame
// nothing. It all stays loaded, whatever scenes come and go.

#include "rendering/resources/decodedImage.h"
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class ResourceSystem;

class AssetPreloads {
public:
  // Starts reading a file (relative to assets/ or resolved), by its extension: a model (.obj, .gltf, .glb), an image
  // (read as colors), or a .json: a material file, or a scene or prefab, for the models, images, materials and sounds
  // in it and in the prefabs it has. False, with a warning, when it is none of these or is not there.
  bool add(ResourceSystem &resources, const std::string &path);
  // In lower case, with its dot
  static std::string extensionOf(const std::string &path);

  // Takes what the workers finished and makes what is left for the main thread, for `budgetMs` at most (and one file at
  // least); with `wait`, all of it now. True when that was the last of it.
  bool update(ResourceSystem &resources, bool wait, double budgetMs);

  bool active() const { return !m_items.empty() || !m_reads.empty(); }
  // How much there is since nothing was asked for, and how much of it is done: nothing until every .json is read, as
  // it is not known yet how much they have
  size_t total() const { return m_items.size() + m_reads.size(); }
  size_t done() const { return m_reads.empty() ? m_done : 0; }
  // The share of it that is done, which never goes back while more is asked for
  float progress() const { return active() ? m_progress : 1.0f; }

  // What a scene waits for is what was asked for before it: it keeps asked(), and waits while pending() of that
  uint64_t asked() const { return m_asked; }
  bool pending(uint64_t asked) const;

  // The sounds found in prefabs and scenes, once each time; they are not counted
  std::vector<std::string> takeSounds() { return std::exchange(m_sounds, {}); }
  // Whether the loading screen shows for them
  bool showsScreen() const { return m_showsScreen && active(); }
  void showScreen() { m_showsScreen = active(); }

  // Forgets what is not done; what is stays loaded
  void clear();

private:
  struct Found {
    std::vector<std::string> models, materials, sounds;
    std::vector<std::pair<std::string, TextureKind>> textures;
  };
  struct Item {
    enum class Kind { Texture, Model, Material } kind;
    std::string path;
    TextureKind texture = TextureKind::Color;
    bool done = false;
    uint64_t asked = 0; // when: see pending()
  };
  struct Read {
    std::future<Found> found;
    uint64_t asked = 0;
  };
  static Found readJson(const std::string &path);
  void want(ResourceSystem &resources, const Found &found, uint64_t asked);

  std::vector<Read> m_reads;
  std::vector<Item> m_items;
  std::vector<std::string> m_sounds;
  uint64_t m_asked = 0;
  size_t m_done = 0;
  float m_progress = 0.0f;
  bool m_showsScreen = false;
};
