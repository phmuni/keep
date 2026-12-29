// What takes the video memory: things of one name add up, groups by what they are for, files by their path, everything
// in a scene is in a group of its own, and the Profiler's Memory tab.

#include "editor/editorUISystem.h"
#include "editorWidgets.h"
#include "engine/engine.h"
#include "gpu/gpu.h"
#include "rendering/videoMemory.h"
#include "testing.h"
#include <memory>
#include <string>

namespace {
const VideoMemoryGroup *groupOf(const VideoMemory &memory, const std::string &name) {
  for (const VideoMemoryGroup &group : memory.groups)
    if (group.name == name)
      return &group;
  return nullptr;
}

const VideoMemoryItem *itemOf(const VideoMemory &memory, const std::string &group, const std::string &name) {
  if (const VideoMemoryGroup *found = groupOf(memory, group))
    for (const VideoMemoryItem &item : found->items)
      if (item.name == name)
        return &item;
  return nullptr;
}

const VideoMemoryItem *itemEndingIn(const VideoMemory &memory, const std::string &group, const std::string &end) {
  if (const VideoMemoryGroup *found = groupOf(memory, group))
    for (const VideoMemoryItem &item : found->items)
      if (item.name.size() >= end.size() && item.name.compare(item.name.size() - end.size(), end.size(), end) == 0)
        return &item;
  return nullptr;
}
} // namespace

TEST_CASE(video_memory_is_sorted_into_groups_with_the_largest_first) {
  gpu::MemoryUse use;
  use.used = 1000;
  use.budget = 5000;
  use.reserved = 30;
  use.outside = 7;
  use.items = {{"image: a/wall.png", 1, 100},
               {"mesh: a/house.glb", 3, 50},
               {"image: b/sun shadows.png", 1, 200},
               {"sun shadows", 1, 400},
               {"ao before its blur", 1, 10},
               {"aorta", 2, 5},
               {"image", 1, 1},
               {"", 1, 2}};
  const VideoMemory memory = sortVideoMemory(use);
  CHECK_EQ(memory.used, 1000u);
  CHECK_EQ(memory.budget, 5000u);
  CHECK_EQ(memory.reserved, 30u);
  CHECK_EQ(memory.outside, 7u);
  CHECK_EQ(memory.groups.size(), 5u);
  if (memory.groups.size() != 5)
    return;
  CHECK_EQ(memory.groups[0].name, std::string("Shadows"));
  CHECK_EQ(memory.groups[1].name, std::string("Textures"));
  CHECK_EQ(memory.groups[1].bytes, 301u);
  CHECK_EQ(memory.groups[1].count, 3);
  CHECK_EQ(memory.groups[1].items[0].name, std::string("b/sun shadows.png")); // a file is never told by its own name
  CHECK_EQ(memory.groups[2].name, std::string("Models"));
  CHECK_EQ(memory.groups[2].items[0].name, std::string("a/house.glb"));
  CHECK_EQ(memory.groups[3].name, std::string("Screen"));
  CHECK_EQ(memory.groups[4].name, std::string("Other")); // whole words: "aorta" is not "ao"
  CHECK(itemOf(memory, "Other", "aorta") && itemOf(memory, "Other", "(no name)"));
}

TEST_CASE(video_memory_counts_what_is_made_and_forgets_what_is_destroyed) {
  constexpr size_t kBytes = 8u << 20;
  gpu::Buffer first = gpu::createBuffer(kBytes, nullptr, "memory test");
  gpu::Buffer second = gpu::createBuffer(kBytes, nullptr, "memory test");
  gpu::TextureDesc desc;
  desc.width = desc.height = 512;
  desc.name = "memory test picture";
  gpu::Texture picture = gpu::createTexture(desc);
  const VideoMemory memory = engine.videoMemory();
  CHECK(memory.used > 0 && memory.budget > 0);
  const VideoMemoryItem *buffers = itemOf(memory, "Other", "memory test");
  CHECK(buffers && buffers->count == 2 && buffers->bytes >= 2 * kBytes && buffers->bytes < 3 * kBytes);
  const VideoMemoryItem *texture = itemOf(memory, "Other", "memory test picture");
  CHECK(texture && texture->count == 1 && texture->bytes >= 512u * 512u * 4u);
  uint64_t listed = 0;
  for (const VideoMemoryGroup &group : memory.groups)
    listed += group.bytes;
  CHECK(listed + memory.reserved <= memory.used);
  gpu::destroy(first);
  gpu::destroy(second);
  gpu::destroy(picture);
  CHECK(!groupOf(engine.videoMemory(), "Other"));
}

// The scene with everything the renderer can be asked for and the editor over it: nothing it makes is under "Other"
#define CHECK_SCENE(scene, ...)                                                                                        \
  engine.graphics().setSsao(true);                                                                                     \
  engine.graphics().setSsr(true);                                                                                      \
  engine.graphics().setTaa(true);                                                                                      \
  engine.setToggle(Toggle::Bloom, true);                                                                               \
  engine.setToggle(Toggle::ShowUI, true);                                                                              \
  engine.loadScene("../examples/assets/scenes/" scene);                                                                \
  steps.step(40, [&engine]() {                                                                                         \
    const VideoMemory memory = engine.videoMemory();                                                                   \
    for (const char *name : {__VA_ARGS__})                                                                             \
      if (!groupOf(memory, name))                                                                                      \
        testing::fail(__FILE__, __LINE__, std::string("no group ") + name);                                            \
    if (const VideoMemoryGroup *other = groupOf(memory, "Other"))                                                      \
      for (const VideoMemoryItem &item : other->items)                                                                 \
        testing::fail(__FILE__, __LINE__, "in no group: " + item.name);                                                \
  })

TEST_CASE(video_memory_everything_of_a_meadow_is_in_a_group) {
  CHECK_SCENE("meadow.json", "Textures", "Models", "Shadows", "Screen", "Terrain and grass", "Interface",
              "Skies and reflections");
}

TEST_CASE(video_memory_everything_of_a_baked_place_is_in_a_group) {
  CHECK_SCENE("../games/duel/scenes/catacombs.json", "Models", "Baked light", "Shadows", "Screen", "Interface");
}

TEST_CASE(video_memory_names_the_files_of_models_and_images) {
  engine.loadScene("../assets/games/knight/scenes/character.json");
  steps.step(5, [&engine]() {
    const VideoMemory memory = engine.videoMemory();
    CHECK(itemEndingIn(memory, "Models", ".glb") != nullptr);
    CHECK(itemEndingIn(memory, "Textures", ".glb") != nullptr); // the images inside it
  });
}

TEST_CASE(video_memory_of_a_burst_of_uploads_is_given_back) {
  static constexpr size_t kBurst = 40, kPiece = 3u << 20; // each in a block of its own, which is 4 MB
  static const auto sent = [](const Engine &of) {
    const VideoMemory memory = of.videoMemory();
    const VideoMemoryItem *blocks = itemOf(memory, "Sent each frame", "frame memory");
    return blocks ? blocks->bytes + memory.outside : memory.outside;
  };
  auto before = std::make_shared<uint64_t>(0);
  steps.step(3, [&engine, before] {
    *before = sent(engine);
    for (size_t i = 0; i < kBurst; ++i)
      CHECK(gpu::allocate(kPiece).data != nullptr);
    CHECK(sent(engine) >= *before + (kBurst - 1) * kPiece);
  });
  // Every frame in flight has blocks of its own, and gives them back after some thirty turns without a use for them
  steps.step(160, [&engine, before] { CHECK(sent(engine) <= *before + 4 * kPiece); });
}

TEST_CASE(video_memory_of_frames_that_need_several_blocks_is_kept) {
  static constexpr size_t kPieces = 6, kPiece = 3u << 20;
  static const auto blocksNow = [](const Engine &of) {
    const VideoMemory memory = of.videoMemory();
    const VideoMemoryItem *blocks = itemOf(memory, "Sent each frame", "frame memory");
    return std::make_pair(blocks ? blocks->count : 0, memory.outside);
  };
  auto settled = std::make_shared<std::pair<int, uint64_t>>();
  static constexpr int kSettled = 10, kFrames = 150;
  for (int frame = 0; frame < kFrames; ++frame)
    steps.step(1, [&engine, settled, frame] {
      for (size_t i = 0; i < kPieces; ++i)
        CHECK(gpu::allocate(kPiece).data != nullptr);
      if (frame == kSettled)
        *settled = blocksNow(engine);
      else if (frame > kSettled)
        CHECK(blocksNow(engine) == *settled); // none let go of and made again
    });
}

TEST_CASE(video_memory_tab_of_the_profiler_opens_a_group_and_stays_up_frozen) {
  using testing::widgets::press;
  engine.setWindowSize(1500, 1300); // the table has to fit
  engine.setToggle(Toggle::ShowUI, true);
  engine.setToggle(Toggle::ShowProfiler, true);
  steps.step(8, [] { press("Profiler", {std::string("##views"), std::string("Memory")}); });
  // The rows are in a window of the table's own, and named after the table, which is in the tab
  static const auto open = [] {
    const ImGuiWindow *table = testing::widgets::window("Profiler/##memory");
    const testing::widgets::Path row = {std::string("##views"), std::string("Memory"), std::string("##memory"),
                                        std::string("Screen")};
    return table ? table->StateStorage.GetInt(testing::widgets::id("Profiler", row), -1) : -1;
  };
  steps.step(3, [] {
    CHECK_EQ(open(), -1);
    press("Profiler", {std::string("##views"), std::string("Memory"), std::string("##memory"), std::string("Screen")});
  });
  steps.step(3, [] {
    CHECK_EQ(open(), 1);
    press("Profiler", {std::string("Freeze")});
  });
  steps.step(3, [] {
    CHECK_EQ(open(), 1);
    press("Profiler", {std::string("##views"), std::string("Time")});
  });
  // Closed while frozen, it reads again when it is back
  static const auto readAt = [](Engine &of) {
    return of.getSystemManager().getSystem<EditorUISystem>().profilerPanel().memoryReadAt();
  };
  steps.step(3, [&engine] {
    CHECK(readAt(engine) < 0.0); // the other tab
    press("Profiler", {std::string("##views"), std::string("Memory")});
  });
  steps.step(3, [&engine] {
    CHECK(readAt(engine) >= 0.0);
    engine.setToggle(Toggle::ShowProfiler, false);
  });
  steps.step(3, [&engine] {
    CHECK(readAt(engine) < 0.0);
    engine.setToggle(Toggle::ShowProfiler, true);
  });
  steps.step(8, [&engine] {
    CHECK(readAt(engine) >= 0.0);
    engine.setToggle(Toggle::ShowProfiler, false);
  });
}
