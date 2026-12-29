#pragma once
// Shared tinygltf3 image extraction helpers used by meshGlb.cpp and modelExtract.cpp.

#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <tiny_gltf_loader/tiny_gltf_v3.h>
#include <vector>

namespace gltfImages {

inline std::string toStdString(const tg3_str &value) {
  if (!value.data || value.len == 0)
    return {};
  return std::string(value.data, value.len);
}

// glTF image URIs are percent-encoded ("my%20texture.png")
inline std::string decodeUri(std::string_view uri) {
  std::string result;
  result.reserve(uri.size());
  for (size_t i = 0; i < uri.size(); ++i) {
    if (uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
      result.push_back(static_cast<char>(std::stoi(std::string(uri.substr(i + 1, 2)), nullptr, 16)));
      i += 2;
    } else {
      result.push_back(uri[i]);
    }
  }
  return result;
}

// Relative to the model's folder, like OBJ texture paths: ResourceSystem::loadModel prepends the base directory
inline std::string textureFileUri(const tg3_model &model, int32_t textureIndex) {
  if (textureIndex < 0 || textureIndex >= static_cast<int32_t>(model.textures_count))
    return {};

  const tg3_texture &texture = model.textures[textureIndex];
  if (texture.source < 0 || texture.source >= static_cast<int32_t>(model.images_count))
    return {};

  const tg3_image &image = model.images[texture.source];
  if (image.uri.len == 0 || tg3_is_data_uri(image.uri.data, image.uri.len))
    return {};

  return decodeUri(std::string_view(image.uri.data, image.uri.len));
}

inline int decodeBase64Char(unsigned char c) {
  if (c >= 'A' && c <= 'Z')
    return static_cast<int>(c - 'A');
  if (c >= 'a' && c <= 'z')
    return static_cast<int>(c - 'a' + 26);
  if (c >= '0' && c <= '9')
    return static_cast<int>(c - '0' + 52);
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

inline std::vector<uint8_t> decodeBase64(std::string_view encoded) {
  std::vector<uint8_t> decoded;
  int value = 0;
  int bits = -8;

  for (unsigned char c : encoded) {
    if (std::isspace(c) || c == '=')
      continue;

    int digit = decodeBase64Char(c);
    if (digit < 0)
      return {};

    value = ((value << 6) | digit) & 0xFFFF; // only the last 14 bits are ever read
    bits += 6;
    if (bits >= 0) {
      decoded.push_back(static_cast<uint8_t>((value >> bits) & 0xFF));
      bits -= 8;
    }
  }

  return decoded;
}

inline std::vector<uint8_t> extractImageBytes(const tg3_model &model, const tg3_image &image) {
  if (image.image.data && image.image.count > 0)
    return std::vector<uint8_t>(image.image.data, image.image.data + image.image.count);

  if (image.buffer_view >= 0 && image.buffer_view < static_cast<int32_t>(model.buffer_views_count)) {
    const tg3_buffer_view &bufferView = model.buffer_views[image.buffer_view];
    if (bufferView.buffer >= 0 && bufferView.buffer < static_cast<int32_t>(model.buffers_count)) {
      const tg3_buffer &buffer = model.buffers[bufferView.buffer];
      size_t offset = static_cast<size_t>(bufferView.byte_offset);
      size_t length = static_cast<size_t>(bufferView.byte_length);
      if (buffer.data.data && offset <= buffer.data.count && length <= buffer.data.count - offset) {
        return std::vector<uint8_t>(buffer.data.data + offset, buffer.data.data + offset + length);
      }
    }
  }

  if (image.uri.data && image.uri.len > 0 && tg3_is_data_uri(image.uri.data, image.uri.len)) {
    std::string_view uri(image.uri.data, image.uri.len);
    auto comma = uri.find(',');
    if (comma != std::string_view::npos) {
      std::string_view payload = uri.substr(comma + 1);
      return decodeBase64(payload);
    }
  }

  return {};
}

// MeshData::images has the file's images, each read as the first thing that a material uses it for (color, normals,
// metal and roughness, occlusion), then one more for each other use of the same image: every use keeps other channels.
struct ImageUse {
  int32_t source; // the file's own image
  TextureKind kind;
};

inline std::vector<ImageUse> imageUses(const tg3_model &gltf) {
  constexpr std::array<TextureKind, 4> kKinds{TextureKind::Color, TextureKind::Normal, TextureKind::MetalRough,
                                              TextureKind::Occlusion};
  std::vector<std::array<bool, kKinds.size()>> used(gltf.images_count);
  const auto use = [&](int32_t texture, size_t kind) {
    if (texture < 0 || texture >= static_cast<int32_t>(gltf.textures_count))
      return;
    const int32_t image = gltf.textures[texture].source;
    if (image >= 0 && image < static_cast<int32_t>(gltf.images_count))
      used[static_cast<size_t>(image)][kind] = true;
  };
  for (uint32_t i = 0; i < gltf.materials_count; ++i) {
    const tg3_material &material = gltf.materials[i];
    use(material.pbr_metallic_roughness.base_color_texture.index, 0);
    use(material.emissive_texture.index, 0);
    use(material.normal_texture.index, 1);
    use(material.pbr_metallic_roughness.metallic_roughness_texture.index, 2);
    use(material.occlusion_texture.index, 3);
  }
  std::vector<ImageUse> uses, others;
  for (size_t i = 0; i < used.size(); ++i) {
    bool first = true;
    for (size_t kind = 0; kind < kKinds.size(); ++kind)
      if (used[i][kind]) {
        (first ? uses : others).push_back({static_cast<int32_t>(i), kKinds[kind]});
        first = false;
      }
    if (first) // no material has it
      uses.push_back({static_cast<int32_t>(i), TextureKind::Color});
  }
  uses.insert(uses.end(), others.begin(), others.end());
  return uses;
}

// The file's own image that `image` of MeshData::images is made from, or -1
inline int sourceImage(const tg3_model &gltf, int image) {
  if (image < static_cast<int>(gltf.images_count))
    return image;
  const std::vector<ImageUse> uses = imageUses(gltf);
  return static_cast<size_t>(image) < uses.size() ? uses[static_cast<size_t>(image)].source : -1;
}

} // namespace gltfImages
