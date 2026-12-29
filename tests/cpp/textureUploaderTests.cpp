// Texture bytes sent over several frames (textureUploader.h), and textures left uncompressed sent as RGBA.

#include "engine/engine.h"
#include "gpu/owned.h"
#include "rendering/resources/decodedImage.h"
#include "rendering/resources/mesh.h"
#include "rendering/resources/texturePicture.h"
#include "rendering/resources/textureProcessing.h"
#include "rendering/resources/textureUploader.h"
#include "systems/render/modelExtract.h"
#include "systems/render/resourceSystem.h"
#include "testing.h"
#include "texels.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

TEST_CASE(texture_uploads_keep_each_texture_its_own_bytes) {
  // Many small textures sent one after the other, a piece of each at a time
  constexpr int kCount = 24;
  std::vector<gpu::OwnedTexture> textures;
  for (int i = 0; i < kCount; ++i) {
    DecodedImage image;
    image.width = image.height = 1 << (i % 5); // 1 to 16 a side, so several levels each
    image.channels = 4;
    image.kind = TextureKind::Data; // kept uncompressed, so the bytes come back exactly
    image.pixels.assign(static_cast<size_t>(image.width) * image.height * 4, static_cast<uint8_t>(10 + i * 9));
    TextureProcessing::prepare(image); // its mip levels
    textures.push_back(TextureUploader::upload(std::move(image)));
  }
  for (int frame = 0; frame < 100 && TextureUploader::pendingCount() > 0; ++frame)
    TextureUploader::pump(1024);
  CHECK_EQ(TextureUploader::pendingCount(), size_t(0));
  for (int i = 0; i < kCount; ++i) {
    const int levels = (i % 5) + 1;
    for (int level = 0; level < levels; ++level) {
      const std::vector<uint8_t> texels = testing::texelsOf<uint8_t>(textures[static_cast<size_t>(i)], level);
      const size_t side = static_cast<size_t>(std::max(1, (1 << (i % 5)) >> level));
      CHECK_EQ(texels.size(), side * side * 4);
      size_t wrong = 0;
      for (uint8_t value : texels)
        wrong += value != static_cast<uint8_t>(10 + i * 9) ? 1 : 0;
      CHECK_EQ(wrong, size_t(0));
    }
  }
}

TEST_CASE(uncompressed_rgb_textures_are_prepared_as_rgba) {
  DecodedImage image;
  image.width = image.height = 4;
  image.channels = 3;
  image.kind = TextureKind::Data; // never compressed
  for (int i = 0; i < 4 * 4 * 3; ++i)
    image.pixels.push_back(static_cast<uint8_t>(i * 5));
  const std::vector<uint8_t> rgb = image.pixels;
  TextureProcessing::prepare(image);
  CHECK(!image.compressed());
  CHECK_EQ(image.channels, 4);
  CHECK_EQ(image.pixels.size(), size_t(4 * 4 * 4));
  for (size_t texel = 0; texel < 16; ++texel) {
    CHECK_EQ(int(image.pixels[texel * 4 + 0]), int(rgb[texel * 3 + 0]));
    CHECK_EQ(int(image.pixels[texel * 4 + 1]), int(rgb[texel * 3 + 1]));
    CHECK_EQ(int(image.pixels[texel * 4 + 2]), int(rgb[texel * 3 + 2]));
    CHECK_EQ(int(image.pixels[texel * 4 + 3]), 255);
  }
  // The mip levels too: 2x2 and 1x1, opaque
  CHECK_EQ(image.mipmaps.size(), size_t(2));
  if (image.mipmaps.size() == 2) {
    CHECK_EQ(image.mipmaps[0].size(), size_t(2 * 2 * 4));
    CHECK_EQ(image.mipmaps[1].size(), size_t(4));
    for (const auto &mip : image.mipmaps)
      for (size_t texel = 0; texel < mip.size() / 4; ++texel)
        CHECK_EQ(int(mip[texel * 4 + 3]), 255);
  }

  // Sent and read back: the same colors
  const gpu::OwnedTexture texture = TextureUploader::upload(std::move(image));
  for (int frame = 0; frame < 100 && TextureUploader::pendingCount() > 0; ++frame)
    TextureUploader::pump(SIZE_MAX);
  const std::vector<uint8_t> texels = testing::texelsOf<uint8_t>(texture);
  CHECK_EQ(texels.size(), size_t(4 * 4 * 4));
  for (size_t texel = 0; texel < 16; ++texel)
    CHECK_EQ(int(texels[texel * 4 + 1]), int(rgb[texel * 3 + 1]));

  // Compressed kinds keep their three channels until they are compressed
  DecodedImage normal;
  normal.width = normal.height = 4;
  normal.channels = 3;
  normal.kind = TextureKind::Normal;
  normal.pixels.assign(4 * 4 * 3, 128);
  TextureProcessing::prepare(normal);
  CHECK(normal.compressed());
}

// The smaller copies of leaves keep as much of them, so a tree is as full from afar
TEST_CASE(cut_out_textures_keep_their_leaves_in_the_smaller_copies) {
  constexpr int kSide = 128;
  DecodedImage image;
  image.width = image.height = kSide;
  image.channels = 4;
  image.kind = TextureKind::Color;
  std::vector<uint8_t> leaves(kSide * kSide); // thin, far from alike
  for (int i = 0; i < 200; ++i) {
    const int cx = i * 7919 % kSide, cy = i * 104729 / 7 % kSide, across = 1, up = 2 + i % 6;
    for (int y = std::max(cy - up, 0); y <= std::min(cy + up, kSide - 1); ++y)
      for (int x = std::max(cx - across, 0); x <= std::min(cx + across, kSide - 1); ++x)
        if ((x - cx) * (x - cx) * up * up + (y - cy) * (y - cy) * across * across <= across * across * up * up)
          leaves[static_cast<size_t>(y * kSide + x)] = 1;
  }
  for (int y = 0; y < kSide; ++y)
    for (int x = 0; x < kSide; ++x) {
      const bool leaf = leaves[static_cast<size_t>(y * kSide + x)] != 0;
      const uint8_t green[] = {20, 200, 30, 255}, nothing[] = {255, 0, 255, 0};
      image.pixels.insert(image.pixels.end(), leaf ? green : nothing, (leaf ? green : nothing) + 4);
    }
  TextureProcessing::prepare(image);
  // Compressed where the GPU can: the alpha and one of the colors of each pixel, then
  const auto alphasOf = [&image](size_t level) {
    std::vector<int> alphas;
    if (!image.compressed()) {
      const std::vector<uint8_t> &rgba = level == 0 ? image.pixels : image.mipmaps[level - 1];
      for (size_t i = 3; i < rgba.size(); i += 4)
        alphas.push_back(rgba[i]);
      return alphas;
    }
    const std::vector<uint8_t> &blocks = image.compressedLevels[level];
    for (size_t block = 0; block + 16 <= blocks.size(); block += 16) { // BC3
      const int first = blocks[block], second = blocks[block + 1];
      uint64_t which = 0;
      for (int i = 0; i < 6; ++i)
        which |= uint64_t(blocks[block + 2 + i]) << (8 * i);
      for (int i = 0; i < 16; ++i, which >>= 3) {
        const int k = int(which & 7);
        alphas.push_back(k == 0           ? first
                         : k == 1         ? second
                         : first > second ? ((8 - k) * first + (k - 1) * second) / 7
                         : k == 6         ? 0
                         : k == 7         ? 255
                                          : ((6 - k) * first + (k - 1) * second) / 5);
      }
    }
    return alphas;
  };
  const auto cover = [&](size_t level) {
    const std::vector<int> alphas = alphasOf(level);
    return double(std::count_if(alphas.begin(), alphas.end(), [](int alpha) { return alpha >= 128; })) /
           double(alphas.size());
  };
  const double whole = cover(0);
  CHECK(whole > 0.03 && whole < 0.4);
  for (size_t level = 1; (kSide >> level) >= 16; ++level)
    CHECK(cover(level) > whole * 0.75 && cover(level) < whole * 1.5);
}

// A map with occlusion in red, roughness in green and metal in blue, each a ramp of its own
static DecodedImage packedMap(TextureKind kind, int channels = 3) {
  DecodedImage image;
  image.width = image.height = 64;
  image.channels = channels;
  image.kind = kind;
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      const int values[4] = {x * 4, 255 - y * 4, (x + y) * 2, 90};
      for (int c = 0; c < channels; ++c)
        image.pixels.push_back(static_cast<uint8_t>(values[c]));
    }
  return image;
}

TEST_CASE(roughness_with_metal_and_occlusion_are_compressed_apart_and_read_where_they_were) {
  for (const int channels : {3, 4})
    for (const TextureKind kind : {TextureKind::MetalRough, TextureKind::Occlusion}) {
      const bool occlusion = kind == TextureKind::Occlusion;
      DecodedImage image = packedMap(kind, channels);
      TextureProcessing::prepare(image);
      if (gpu::limits().compressedTextures)
        CHECK(image.compressedFormat == (occlusion ? gpu::Format::BC4 : gpu::Format::BC5));
      const gpu::OwnedTexture texture = TextureUploader::upload(std::move(image));
      const TexturePicture picture = readPicture(texture, 64); // as a shader reads it
      CHECK_EQ(picture.pixels.size(), size_t(64 * 64));
      if (picture.pixels.size() != 64 * 64)
        return;
      int worst = 0;
      for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
          const glm::u8vec4 read = picture.pixels[static_cast<size_t>(y) * 64 + static_cast<size_t>(x)];
          const int red = occlusion ? x * 4 : 255;
          const int green = occlusion ? x * 4 : 255 - y * 4;
          const int blue = occlusion ? x * 4 : (x + y) * 2;
          worst = std::max({worst, std::abs(read.r - red), std::abs(read.g - green), std::abs(read.b - blue)});
        }
      CHECK(worst <= 3);
    }
}

TEST_CASE(a_gray_map_is_the_roughness_and_the_metal) {
  DecodedImage image = packedMap(TextureKind::MetalRough, 1);
  TextureProcessing::prepare(image);
  const gpu::OwnedTexture texture = TextureUploader::upload(std::move(image));
  const TexturePicture picture = readPicture(texture, 64);
  CHECK_EQ(picture.pixels.size(), size_t(64 * 64));
  if (picture.pixels.size() == 64 * 64) {
    CHECK(std::abs(picture.pixels[40].g - 160) <= 3);
    CHECK(std::abs(picture.pixels[40].b - 160) <= 3);
  }
}

TEST_CASE(one_file_loaded_as_roughness_and_as_occlusion_is_two_textures_of_one_path) {
  auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
  const std::string file = PathUtils::normalizeSeparators(EngineConfig::resolvePath("../tests/fixtures/pbr/orm.png"));
  const gpu::Texture rough = resources.loadTexture(file, TextureKind::MetalRough);
  const gpu::Texture occlusion = resources.loadTexture(file, TextureKind::Occlusion);
  CHECK(rough && occlusion && !(rough == occlusion));
  CHECK(resources.loadTexture(file, TextureKind::Occlusion) == occlusion);
  CHECK_EQ(resources.getTexturePath(rough), file);
  CHECK_EQ(resources.getTexturePath(occlusion), file); // what a scene or a material file saves
  resources.preloadTextures({{file, TextureKind::Occlusion}});
  CHECK_EQ(resources.preloadedTextureCount(), size_t(0)); // already loaded
  CHECK(!resources.isTexturePending(file));
  // A shader that takes the same file as a texture of its own reads all its channels
  const gpu::Texture whole = resources.loadTexture(file, TextureKind::Color);
  CHECK(whole && !(whole == rough) && !(whole == occlusion));
  CHECK_EQ(resources.getTexturePath(whole), file);
  CHECK(gpu::descOf(whole).channels == gpu::Channels::InOrder);
}

TEST_CASE(a_model_with_occlusion_roughness_and_metal_in_one_image_has_it_twice_and_extracts_it_once) {
  namespace fs = std::filesystem;
  const fs::path folder = fs::temp_directory_path() / "keep_packed_map";
  fs::remove_all(folder);
  fs::create_directories(folder);
  const std::string file = (folder / "inside.gltf").generic_string();
  fs::copy_file(EngineConfig::resolvePath("../tests/fixtures/pbr/pbr_inside.gltf"), file);
  for (const bool cached : {false, true}) {
    const MeshData data = Mesh::parse(file);
    CHECK(data.loaded && data.fromCache == cached);
    CHECK_EQ(data.images.size(), size_t(2));
    CHECK_EQ(data.materials.size(), size_t(2));
    if (data.images.size() != 2 || data.materials.size() != 2)
      return;
    CHECK(data.images[0].kind == TextureKind::MetalRough && data.images[1].kind == TextureKind::Occlusion);
    CHECK(!data.images[0].empty() && !data.images[1].empty());
    CHECK_EQ(data.materials[0].metallicRoughnessImage, 0);
    CHECK_EQ(data.materials[0].occlusionImage, 1);
    CHECK_EQ(data.materials[1].occlusionImage, -1);
  }
  auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
  const uint32_t mesh = resources.loadMesh(file);
  const MtlMaterialData material = resources.getMesh(mesh).getMtlMaterials()[0];
  CHECK(material.metallicRoughnessTextureId && material.occlusionTextureId);
  const auto files =
      extractTextures(resources, mesh, {material.metallicRoughnessTextureId, material.occlusionTextureId});
  CHECK_EQ(files.size(), size_t(2));
  if (files.size() == 2) {
    const ExtractedTexture &rough = files.at(material.metallicRoughnessTextureId);
    const ExtractedTexture &occlusion = files.at(material.occlusionTextureId);
    CHECK(!rough.file.empty() && fs::exists(rough.file));
    CHECK_EQ(rough.file, occlusion.file);
    CHECK(rough.kind == TextureKind::MetalRough && occlusion.kind == TextureKind::Occlusion);
  }
  fs::remove_all(folder);
}

TEST_CASE(an_image_of_colors_that_is_also_a_map_keeps_its_colors) {
  namespace fs = std::filesystem;
  const fs::path folder = fs::temp_directory_path() / "keep_colors_and_map";
  fs::remove_all(folder);
  fs::create_directories(folder);
  std::ifstream in(EngineConfig::resolvePath("../tests/fixtures/pbr/pbr_inside.gltf"));
  nlohmann::json model = nlohmann::json::parse(in);
  model["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", 0}};
  model["materials"][1]["emissiveTexture"] = {{"index", 0}};
  const std::string file = (folder / "all.gltf").generic_string();
  std::ofstream(file) << model;
  for (int round = 0; round < 2; ++round) { // parsed, then from the cache
    const MeshData data = Mesh::parse(file);
    CHECK_EQ(data.images.size(), size_t(3));
    if (data.images.size() != 3 || data.materials.size() != 2)
      return;
    const auto kindOf = [&](int image) { return data.images.at(static_cast<size_t>(image)).kind; };
    CHECK(kindOf(data.materials[0].diffuseImage) == TextureKind::Color);
    CHECK(kindOf(data.materials[1].emissionImage) == TextureKind::Color);
    CHECK(kindOf(data.materials[0].metallicRoughnessImage) == TextureKind::MetalRough);
    CHECK(kindOf(data.materials[0].occlusionImage) == TextureKind::Occlusion);
  }
  fs::remove_all(folder);
}

// Sizes that no whole number of blocks covers, and a gray map with an alpha, which is not the metal
TEST_CASE(maps_of_odd_sizes_and_with_an_alpha_are_compressed_whole) {
  for (const TextureKind kind : {TextureKind::MetalRough, TextureKind::Occlusion}) {
    DecodedImage image;
    image.width = 5;
    image.height = 3;
    image.channels = 2;
    image.kind = kind;
    for (int i = 0; i < 15; ++i)
      image.pixels.insert(image.pixels.end(), {120, 30});
    const gpu::OwnedTexture texture = TextureUploader::upload(std::move(image));
    CHECK_EQ(gpu::descOf(texture).levels, 3);
    for (const int size : {8, 1}) {
      const TexturePicture picture = readPicture(texture, size);
      CHECK(!picture.pixels.empty());
      for (const glm::u8vec4 &pixel : picture.pixels)
        CHECK(std::abs(pixel.g - 120) <= 2 && std::abs(pixel.b - 120) <= 2);
    }
  }
}

// What a GPU without block compression gets: the channels as they are, one texel wide too
TEST_CASE(maps_that_are_not_compressed_keep_their_channels_apart) {
  DecodedImage image;
  image.width = image.height = 1;
  image.channels = 2; // roughness and metal, as prepare() leaves them
  image.kind = TextureKind::MetalRough;
  image.prepared = true;
  image.pixels = {200, 40};
  const gpu::OwnedTexture rough = TextureUploader::upload(image);
  CHECK(gpu::descOf(rough).format == gpu::Format::RG8);
  TexturePicture picture = readPicture(rough, 1);
  CHECK(picture.pixels.size() == 1 && picture.pixels[0] == glm::u8vec4(255, 200, 40, 255));

  image.channels = 1;
  image.kind = TextureKind::Occlusion;
  image.pixels = {77};
  const gpu::OwnedTexture occlusion = TextureUploader::upload(image);
  CHECK(gpu::descOf(occlusion).format == gpu::Format::R8);
  picture = readPicture(occlusion, 1);
  CHECK(picture.pixels.size() == 1 && picture.pixels[0] == glm::u8vec4(77, 77, 77, 255));
}
