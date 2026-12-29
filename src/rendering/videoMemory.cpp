#include "rendering/videoMemory.h"

#include <algorithm>
#include <string_view>

namespace {

struct Kind {
  const char *group;
  std::vector<std::string_view> names; // whole words that a name starts with
};

const std::vector<Kind> &kinds() {
  static const std::vector<Kind> list = {
      {"Textures", {"image", "solid color", "missing texture", "white"}},
      {"Models", {"mesh", "impostor", "decals"}},
      {"Shadows", {"sun shadows", "moving sun shadows", "point shadows", "moving point shadows"}},
      {"Baked light", {"lightmap", "light probes"}},
      {"Skies and reflections", {"ibl", "cubemap", "probe capture"}},
      {"Terrain and grass", {"terrain", "grass"}},
      {"Screen",
       {"scene", "prepass", "reflections", "reflections'", "ao", "ssao", "fog", "taa", "depth of field", "exposure",
        "bloom", "display", "fxaa", "upscaled", "sharpened", "screen", "occlusion buffer"}},
      {"Interface", {"ui", "editor fonts", "logo", "material preview", "preview sphere"}},
      {"Sent each frame", {"frame memory", "read back", "picture to read"}},
  };
  return list;
}

bool startsWith(std::string_view name, std::string_view words) {
  return name.substr(0, words.size()) == words &&
         (name.size() == words.size() || name[words.size()] == ' ' || name[words.size()] == ':');
}

const char *groupOf(std::string_view name) {
  for (const Kind &kind : kinds())
    for (const std::string_view words : kind.names)
      if (startsWith(name, words))
        return kind.group;
  return "Other";
}

std::string shownName(const std::string &name) {
  for (const std::string_view prefix : {"image: ", "mesh: "})
    if (std::string_view(name).substr(0, prefix.size()) == prefix)
      return name.substr(prefix.size());
  return name.empty() ? "(no name)" : name;
}

template <typename T> void largestFirst(std::vector<T> &list) {
  std::sort(list.begin(), list.end(),
            [](const T &a, const T &b) { return a.bytes != b.bytes ? a.bytes > b.bytes : a.name < b.name; });
}

} // namespace

VideoMemory sortVideoMemory(const gpu::MemoryUse &use) {
  VideoMemory memory;
  memory.used = use.used;
  memory.budget = use.budget;
  memory.reserved = use.reserved;
  memory.outside = use.outside;
  for (const gpu::MemoryItem &item : use.items) {
    const std::string_view name = groupOf(item.name);
    auto group = std::find_if(memory.groups.begin(), memory.groups.end(),
                              [&](const VideoMemoryGroup &each) { return each.name == name; });
    if (group == memory.groups.end())
      group = memory.groups.insert(group, VideoMemoryGroup{std::string(name)});
    group->count += item.count;
    group->bytes += item.bytes;
    group->items.push_back({shownName(item.name), item.count, item.bytes});
  }
  for (VideoMemoryGroup &group : memory.groups)
    largestFirst(group.items);
  largestFirst(memory.groups);
  return memory;
}
