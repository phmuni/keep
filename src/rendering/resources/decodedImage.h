#pragma once
// Image pixels decoded on any thread, turned into a texture later on the main thread (Material::uploadTexture).
//
// After TextureProcessing::prepare, an image carries its whole mip chain, either as plain pixels (pixels + mipmaps)
// or compressed for the GPU (compressedLevels), so the main thread only copies bytes and never builds mipmaps.

#include "gpu/types.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What a texture holds: colors (diffuse, emission), tangent-space normals, which are compressed differently (BC5
// keeps X and Y precisely; Z is rebuilt in the shader) and must never be stood in for by a color, or Data: values
// read per channel (a height map), which are not colors and are kept uncompressed
//
// MetalRough and Occlusion keep only the channels that are read of such a map (green: roughness, blue: metal; red:
// occlusion), compressed each on its own. The two are often one file: it is then read once as each.
enum class TextureKind { Color, Normal, Data, MetalRough, Occlusion };

struct DecodedImage {
  int width = 0;
  int height = 0;
  int channels = 0; // 1 to 4, a byte each
  TextureKind kind = TextureKind::Color;
  bool prepared = false;       // TextureProcessing::prepare is done with it: `channels` are the ones that are kept
  bool none = false;           // it is known to have no pixels: a model's image that is a file of its own
  std::vector<uint8_t> pixels; // level 0, bottom row first, tightly packed

  // Levels 1, 2... of `pixels`, each half the size of the previous one; empty means the GPU makes them
  std::vector<std::vector<uint8_t>> mipmaps;

  // When set (BC1, BC3, BC4 or BC5), the image is in compressedLevels (level 0 first) instead of pixels
  gpu::Format compressedFormat = gpu::Format::None;
  std::vector<std::vector<uint8_t>> compressedLevels;

  bool empty() const { return pixels.empty() && compressedLevels.empty(); }
  bool compressed() const { return compressedFormat != gpu::Format::None; }
};

// What tells the texture of a file read as `kind` from the others: its path, and a mark for each kind but colors, as
// the same file may be there as several. textureFile() gives the path back.
inline constexpr std::string_view kMetalRoughMark = "#metalrough", kOcclusionMark = "#occlusion",
                                  kNormalMark = "#normal", kDataMark = "#data";
inline std::string textureKey(std::string path, TextureKind kind) {
  if (kind == TextureKind::MetalRough)
    path.append(kMetalRoughMark);
  else if (kind == TextureKind::Occlusion)
    path.append(kOcclusionMark);
  else if (kind == TextureKind::Normal)
    path.append(kNormalMark);
  else if (kind == TextureKind::Data)
    path.append(kDataMark);
  return path;
}
inline std::string textureFile(std::string key) {
  for (const std::string_view mark : {kMetalRoughMark, kOcclusionMark, kNormalMark, kDataMark})
    if (key.size() > mark.size() && key.compare(key.size() - mark.size(), mark.size(), mark) == 0) {
      key.resize(key.size() - mark.size());
      break;
    }
  return key;
}
