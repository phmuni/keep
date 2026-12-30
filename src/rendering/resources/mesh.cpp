// Mesh class core: buffer management and loader dispatch by file extension.

#include "rendering/resources/mesh.h"
#include "foundation/config.h"
#include "foundation/fileCache.h"
#include "foundation/guarded.h"
#include "foundation/logger.h"
#include "rendering/resources/clipSharing.h"
#include "rendering/resources/material.h"
#include "rendering/resources/meshCache.h"
#include "rendering/resources/modelImport.h"
#include "rendering/resources/textureProcessing.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <future>
#include <map>
#include <meshoptimizer.h>
#include <xatlas.h>

namespace {

std::string toLowerCopy(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

} // namespace

Mesh::Mesh(std::string filename) {
  MeshData data = parse(std::move(filename));
  upload(data);
}

MeshData Mesh::parse(std::string filename) {
  return Guarded::read("the model " + filename, [&] { return parseFile(filename); });
}

MeshData Mesh::parseFile(std::string filename) {
  MeshData data;
  const std::string originalFilename = filename;
  std::string normalized = PathUtils::normalizeSeparators(std::move(filename));
  std::string extension = toLowerCopy(std::filesystem::path(normalized).extension().string());

  bool loaded = false;
  auto baseDirOf = [](const std::string &path) {
    auto slash = path.rfind('/');
    return slash != std::string::npos ? path.substr(0, slash + 1) : std::string("./");
  };
  if (extension == ".glb" || extension == ".gltf") {
    // Like OBJ files, from the mesh cache after the first time, with the embedded images from the texture cache
    if (MeshCache::read(normalized, data) && loadCachedImages(normalized, data)) {
      refreshLods(normalized, data);
      data.baseDir = baseDirOf(normalized);
      data.fromCache = loaded = true;
    } else {
      data = MeshData{};
      loaded = parseGLB(normalized, data);
      if (loaded)
        generateLods(data);
      if (loaded && !data.animation) // animated models are read from the file each time (the cache has no skeletons)
        MeshCache::write(normalized, data);
    }
  } else if (extension == ".obj") {
    // Parsing a large OBJ takes long; after the first time its result comes from the mesh cache
    if (MeshCache::read(normalized, data)) {
      refreshLods(normalized, data);
      data.baseDir = baseDirOf(normalized);
      data.fromCache = loaded = true;
    } else {
      loaded = parseOBJ(normalized, data);
      if (loaded) {
        generateLods(data);
        MeshCache::write(normalized, data);
      }
    }
  } else {
    loaded = parseOBJ(normalized, data);
    if (!loaded) {
      data = MeshData{};
      loaded = parseGLB(normalized, data);
    }
    if (loaded)
      generateLods(data);
  }

  if (!loaded || data.vertices.empty() || data.indices.empty()) {
    LOG_E("[Mesh] Failed to load: %s", originalFilename.c_str());
    return MeshData{};
  }

  if (data.animation) // `<model>.import.json` may name files whose clips it plays too
    for (const ModelAnimation &shared : readModelAnimations(normalized))
      ClipSharing::addFrom(*data.animation, shared.file, shared.options);

  // Where the vertices are at rest: an animated model's sit in their joints' spaces until skinned
  std::vector<glm::vec3> rest(data.vertices.size());
  for (size_t i = 0; i < data.vertices.size(); ++i)
    rest[i] = data.vertices[i].position;
  if (data.animation && data.skin.size() == data.vertices.size()) {
    const auto &joints = data.animation->restJointMatrices;
    for (size_t i = 0; i < rest.size(); ++i) {
      const VertexSkin &skin = data.skin[i];
      glm::mat4 matrix(0.0f);
      for (int k = 0; k < 4; ++k) {
        const int joint = static_cast<int>(skin.joints[k]);
        if (skin.weights[k] > 0.0f && joint >= 0 && joint < static_cast<int>(joints.size()))
          matrix += joints[joint] * skin.weights[k];
      }
      rest[i] = glm::vec3(matrix * glm::vec4(rest[i], 1.0f));
    }
    // The body at rest, each vertex with the node that moves it most, for shapes fitted to it (hurtboxes)
    MeshAnimation &animation = *data.animation;
    const auto &jointNodes = animation.skeleton.jointNodes;
    animation.bodyPoints.clear();
    animation.bodyPoints.reserve(rest.size());
    for (size_t i = 0; i < rest.size(); ++i) {
      const VertexSkin &skin = data.skin[i];
      int best = -1;
      for (int k = 0; k < 4; ++k) {
        const int joint = static_cast<int>(skin.joints[k]);
        if (skin.weights[k] > 0.0f && joint >= 0 && joint < static_cast<int>(jointNodes.size()) &&
            (best < 0 || skin.weights[k] > skin.weights[best]))
          best = k;
      }
      if (best < 0)
        continue;
      const size_t joint = static_cast<size_t>(skin.joints[best]);
      animation.bodyPoints.push_back({rest[i], jointNodes[joint], joint >= animation.skinJointCount});
    }
  }

  glm::vec3 boundsMin = rest.front();
  glm::vec3 boundsMax = boundsMin;
  for (const glm::vec3 &position : rest) {
    boundsMin = glm::min(boundsMin, position);
    boundsMax = glm::max(boundsMax, position);
  }
  data.boundsCenter = (boundsMin + boundsMax) * 0.5f;
  data.boundsMin = boundsMin;
  data.boundsMax = boundsMax;
  buildCollisionGeometry(data, rest);
  if (!data.animation && data.collisionIndices.size() / 3 > kMaxOccluderTriangles)
    data.innerBlocks = innerBlocksOf(data.collisionVertices, data.collisionIndices);
  for (const glm::vec3 &position : rest)
    data.boundsRadius = glm::max(data.boundsRadius, glm::length(position - data.boundsCenter));
  if (data.animation)
    data.boundsRadius *= 1.5f; // animation reaches past the rest pose: culled a little later

  // Texture files are decoded here too, so the main thread only uploads them; several at once when there are several
  struct File {
    std::string path, key; // key: textureKey()
    TextureKind kind;
  };
  std::vector<File> textures;
  auto collect = [&](const std::string &relativePath, int embeddedImage, TextureKind kind) {
    if (relativePath.empty() || embeddedImage >= 0)
      return;
    std::string path = PathUtils::normalizeSeparators(data.baseDir + relativePath);
    std::string key = textureKey(path, kind);
    if (std::none_of(textures.begin(), textures.end(), [&](const File &file) { return file.key == key; }))
      textures.push_back({std::move(path), std::move(key), kind});
  };
  for (const auto &material : data.materials) {
    collect(material.diffuseTexPath, material.diffuseImage, TextureKind::Color);
    collect(material.normalTexPath, material.normalImage, TextureKind::Normal);
    collect(material.emissionTexPath, material.emissionImage, TextureKind::Color);
    collect(material.metallicRoughnessTexPath, material.metallicRoughnessImage, TextureKind::MetalRough);
    collect(material.occlusionTexPath, material.occlusionImage, TextureKind::Occlusion);
  }
  std::vector<std::future<DecodedImage>> decoding;
  for (size_t i = 1; i < textures.size(); ++i)
    decoding.push_back(std::async(
        std::launch::async, [&texture = textures[i]] { return Material::decodeTexture(texture.path, texture.kind); }));
  if (!textures.empty())
    data.externalImages.emplace(textures[0].key, Material::decodeTexture(textures[0].path, textures[0].kind));
  for (size_t i = 1; i < textures.size(); ++i)
    data.externalImages.emplace(textures[i].key, decoding[i - 1].get());

  data.loaded = true;
  return data;
}

void Mesh::upload(MeshData &data) {
  resetMesh();
  if (!data.loaded)
    return;

  // Embedded images become textures owned by this mesh's materials
  std::vector<gpu::Texture> imageTextures(data.images.size());
  for (size_t i = 0; i < data.images.size(); ++i)
    if (!data.images[i].empty())
      imageTextures[i] = Material::uploadTexture(std::move(data.images[i]), m_file);
  auto textureFor = [&](int image) {
    return image >= 0 && image < static_cast<int>(imageTextures.size()) ? imageTextures[image] : gpu::Texture{};
  };
  for (auto &material : data.materials) {
    material.diffuseTextureId = textureFor(material.diffuseImage);
    material.normalTextureId = textureFor(material.normalImage);
    material.emissionTextureId = textureFor(material.emissionImage);
    material.metallicRoughnessTextureId = textureFor(material.metallicRoughnessImage);
    material.occlusionTextureId = textureFor(material.occlusionImage);
  }
  data.images.clear();

  m_indexCount = baseIndexCount(data);
  m_submeshes = std::move(data.submeshes);
  m_lods = std::move(data.lods);
  m_lodLevels = data.lodLevels;
  m_mtlMaterials = std::move(data.materials);
  m_baseDir = std::move(data.baseDir);
  m_boundsCenter = data.boundsCenter;
  m_boundsRadius = data.boundsRadius;
  m_boundsMin = data.boundsMin;
  m_boundsMax = data.boundsMax;
  m_collisionVertices = std::move(data.collisionVertices);
  m_collisionIndices = std::move(data.collisionIndices);
  m_collisionSubmeshes = std::move(data.collisionSubmeshes);
  m_collisionBlocks = std::move(data.collisionBlocks);
  m_innerBlocks = std::move(data.innerBlocks);
  static uint64_t lastCollisionId = 0; // (uploads are on the main thread only)
  m_collisionId = ++lastCollisionId;

  m_drawOrder.resize(m_submeshes.size());
  for (uint32_t i = 0; i < m_drawOrder.size(); ++i)
    m_drawOrder[i] = i;
  std::sort(m_drawOrder.begin(), m_drawOrder.end(),
            [&](uint32_t a, uint32_t b) { return m_submeshes[a].indexStart < m_submeshes[b].indexStart; });

  createGeometry(data, {});
  if (m_skin)
    m_animation = std::move(data.animation);

  data.vertices = {};
  data.indices = {};
  data.lodVertices = {};
}

bool Mesh::createGeometry(const MeshData &data, const std::vector<glm::vec2> &lightmapUvs) {
  const std::string name = memoryName();
  // One item per vertex, then what the levels' vertices take from the ones they are of
  const auto create = [&](const auto &items, const auto &changed) {
    if (data.lodVertices.empty())
      return gpu::OwnedBuffer(gpu::createBuffer(items.size() * sizeof(items[0]), items.data(), name.c_str()));
    auto all = items;
    all.reserve(items.size() + data.lodVertices.size());
    for (const LodVertex &vertex : data.lodVertices) {
      all.push_back(items[vertex.of]);
      changed(all.back(), vertex);
    }
    return gpu::OwnedBuffer(gpu::createBuffer(all.size() * sizeof(all[0]), all.data(), name.c_str()));
  };
  const auto same = [](auto &, const LodVertex &) {};
  // Skinned: joints and weights in a second buffer, so static meshes do not carry them
  const bool skinned = data.animation && data.skin.size() == data.vertices.size();
  gpu::OwnedBuffer vertices =
      create(data.vertices, [](Vertex &vertex, const LodVertex &moved) { vertex.position = moved.position; });
  gpu::OwnedBuffer indices =
      gpu::createBuffer(data.indices.size() * sizeof(uint32_t), data.indices.data(), name.c_str());
  gpu::OwnedBuffer skin, uvs;
  if (skinned)
    skin = create(data.skin, same);
  if (!lightmapUvs.empty())
    uvs = create(lightmapUvs, same);
  if (!vertices || !indices || (skinned && !skin) || (!lightmapUvs.empty() && !uvs))
    return false;
  m_vertices = std::move(vertices);
  m_indices = std::move(indices);
  m_skin = std::move(skin);
  m_lightmapUvs = std::move(uvs);
  m_vertexCount = static_cast<uint32_t>(data.vertices.size());
  m_allVertices = static_cast<uint32_t>(data.vertices.size() + data.lodVertices.size());
  m_edges.reset();
  ++m_revision;
  return true;
}

namespace {
template <typename T> std::vector<T> readBack(gpu::Buffer buffer, size_t count) {
  std::vector<T> items(count);
  const std::vector<uint8_t> bytes = gpu::read(buffer, count * sizeof(T));
  if (bytes.size() != count * sizeof(T))
    return {};
  std::memcpy(static_cast<void *>(items.data()), bytes.data(), bytes.size());
  return items;
}
} // namespace

MeshGeometry Mesh::readGeometry(int level) const {
  if (!isLoaded())
    return {};
  if (level <= 0)
    return {readBack<Vertex>(m_vertices, m_vertexCount), readBack<uint32_t>(m_indices, m_indexCount)};
  const IndexRange range = lodRange(level);
  return {readBack<Vertex>(m_vertices, m_allVertices), readBack<uint32_t>(m_indices, range.start + range.count)};
}

std::vector<VertexSkin> Mesh::readSkin() const {
  return m_skin ? readBack<VertexSkin>(m_skin, m_vertexCount) : std::vector<VertexSkin>();
}

gpu::Buffer Mesh::edgeBuffer() const {
  if (m_edges || !isLoaded())
    return m_edges;
  const IndexRange last = lodRange(lodCount() - 1); // the levels follow each other, after the full mesh
  const std::vector<uint32_t> indices = readBack<uint32_t>(m_indices, last.start + last.count);
  std::vector<uint32_t> edges;
  edges.reserve(indices.size() * 2);
  for (size_t i = 0; i + 2 < indices.size(); i += 3)
    edges.insert(edges.end(), {indices[i], indices[i + 1], indices[i + 1], indices[i + 2], indices[i + 2], indices[i]});
  m_edges = gpu::createBuffer(edges.size() * sizeof(uint32_t), edges.data(), memoryName().c_str());
  return m_edges;
}

uint64_t Mesh::lightmapHash(size_t vertexCount, const std::vector<uint32_t> &indices) {
  uint64_t hash = 1469598103934665603ull ^ vertexCount;
  for (uint32_t index : indices)
    hash = (hash ^ index) * 1099511628211ull;
  return hash;
}

namespace {
// The triangles in groups of no more than `most`, each together in space: a number for each
std::vector<uint32_t> groupTriangles(const MeshGeometry &geometry, uint32_t most) {
  const uint32_t count = static_cast<uint32_t>(geometry.indices.size() / 3);
  std::vector<glm::vec3> centers(count);
  std::vector<uint32_t> order(count), groups(count);
  for (uint32_t i = 0; i < count; ++i) {
    order[i] = i;
    for (uint32_t corner = 0; corner < 3; ++corner)
      centers[i] += geometry.vertices[geometry.indices[i * 3 + corner]].position / 3.0f;
  }
  std::vector<std::pair<uint32_t, uint32_t>> parts{{0, count}};
  uint32_t made = 0;
  while (!parts.empty()) {
    // Not a structured binding: MSVC 19.52 reads the pair as one 64-bit number and indexes with all of it
    const uint32_t first = parts.back().first, last = parts.back().second;
    parts.pop_back();
    if (last - first <= most) {
      for (uint32_t i = first; i < last; ++i)
        groups[order[i]] = made;
      ++made;
      continue;
    }
    glm::vec3 low = centers[order[first]], high = low;
    for (uint32_t i = first; i < last; ++i) {
      low = glm::min(low, centers[order[i]]);
      high = glm::max(high, centers[order[i]]);
    }
    const glm::vec3 extent = high - low;
    const int axis = extent.x > extent.y ? (extent.x > extent.z ? 0 : 2) : (extent.y > extent.z ? 1 : 2);
    const uint32_t middle = first + (last - first) / 2;
    std::nth_element(order.begin() + first, order.begin() + middle, order.begin() + last,
                     [&](uint32_t a, uint32_t b) { return centers[a][axis] < centers[b][axis]; });
    parts.push_back({first, middle});
    parts.push_back({middle, last});
  }
  return groups;
}
} // namespace

std::shared_ptr<const LightmapUvs> Mesh::makeLightmapUvs(float texelsPerUnit) const {
  return m_lightmap ? m_lightmap : makeLightmapUvs(readGeometry(), texelsPerUnit);
}

std::shared_ptr<const LightmapUvs> Mesh::makeLightmapUvs(const MeshGeometry &geometry, float texelsPerUnit,
                                                         const std::atomic<bool> *stop) {
  if (geometry.indices.size() < 3)
    return nullptr;
  double area = 0.0;
  for (size_t i = 0; i + 2 < geometry.indices.size(); i += 3) {
    const glm::vec3 &a = geometry.vertices[geometry.indices[i]].position;
    area += 0.5 * glm::length(glm::cross(geometry.vertices[geometry.indices[i + 1]].position - a,
                                         geometry.vertices[geometry.indices[i + 2]].position - a));
  }
  if (!(area > 0.0) || !std::isfinite(area))
    return nullptr;

  struct Deleter {
    void operator()(xatlas::Atlas *atlas) const { xatlas::Destroy(atlas); }
  };
  std::unique_ptr<xatlas::Atlas, Deleter> atlas(xatlas::Create());
  xatlas::MeshDecl mesh;
  mesh.vertexCount = static_cast<uint32_t>(geometry.vertices.size());
  mesh.vertexPositionData = &geometry.vertices[0].position;
  mesh.vertexPositionStride = sizeof(Vertex);
  mesh.vertexNormalData = &geometry.vertices[0].normal;
  mesh.vertexNormalStride = sizeof(Vertex);
  mesh.indexCount = static_cast<uint32_t>(geometry.indices.size());
  mesh.indexData = geometry.indices.data();
  mesh.indexFormat = xatlas::IndexFormat::UInt32;
  // The time it takes to find the pieces grows with the square of how many triangles go together: a house of 150
  // thousand takes 49 s whole, and 1 s in groups, for a map 1.2 times as wide
  constexpr uint32_t kTogether = 2000;
  std::vector<uint32_t> groups;
  if (geometry.indices.size() / 3 > kTogether) {
    groups = groupTriangles(geometry, kTogether);
    mesh.faceMaterialData = groups.data();
  }
  if (stop)
    xatlas::SetProgressCallback(
        atlas.get(),
        [](xatlas::ProgressCategory, int, void *data) { return !static_cast<const std::atomic<bool> *>(data)->load(); },
        const_cast<std::atomic<bool> *>(stop));
  if (xatlas::AddMesh(atlas.get(), mesh) != xatlas::AddMeshError::Success)
    return nullptr;
  xatlas::ChartOptions charts;
  charts.normalSeamWeight = 1001.0f; // a hard edge is a cut: light does not bleed around a corner
  xatlas::PackOptions packing;
  // As if for a lightmap this many texels across, the pieces 2 apart there: one for the filtering of each. Never for
  // more than 128 (in a finer one they are only farther apart), nor so few that the margins would be most of it.
  double across = 128.0;
  if (texelsPerUnit > 0.0f)
    across = std::clamp(texelsPerUnit * std::sqrt(area / 0.6), 16.0, 128.0);
  packing.padding = 2;
  packing.texelsPerUnit = static_cast<float>(across * std::sqrt(0.6 / area));
  packing.bruteForce = geometry.indices.size() < 3000;
  xatlas::ComputeCharts(atlas.get(), charts);
  if (stop && *stop)
    return nullptr;
  xatlas::PackCharts(atlas.get(), packing);
  if ((stop && *stop) || atlas->meshCount != 1 || atlas->width == 0 || atlas->height == 0 ||
      atlas->meshes[0].indexCount != geometry.indices.size())
    return nullptr;

  auto made = std::make_shared<LightmapUvs>();
  made->meshHash = lightmapHash(geometry.vertices.size(), geometry.indices);
  const xatlas::Mesh &out = atlas->meshes[0];
  const float size = static_cast<float>(std::max(atlas->width, atlas->height));
  for (uint32_t i = 0; i < out.vertexCount; ++i) {
    made->vertices.push_back(out.vertexArray[i].xref);
    made->uvs.emplace_back(out.vertexArray[i].uv[0] / size, out.vertexArray[i].uv[1] / size);
  }
  made->indices.assign(out.indexArray, out.indexArray + out.indexCount);
  return made;
}

MeshData Mesh::withLightmapUvs(const MeshGeometry &geometry, const LightmapUvs &uvs, std::vector<Submesh> parts,
                               std::vector<MtlMaterialData> materials) {
  if (uvs.indices.size() != geometry.indices.size() || uvs.uvs.size() != uvs.vertices.size() ||
      lightmapHash(geometry.vertices.size(), geometry.indices) != uvs.meshHash)
    return {};
  MeshData data;
  data.vertices.reserve(uvs.vertices.size());
  for (uint32_t vertex : uvs.vertices) {
    if (vertex >= geometry.vertices.size())
      return {};
    data.vertices.push_back(geometry.vertices[vertex]);
  }
  for (uint32_t index : uvs.indices)
    if (index >= data.vertices.size())
      return {};
  data.indices = uvs.indices;
  data.submeshes = std::move(parts);
  data.materials = std::move(materials); // which parts are cut out
  generateLods(data);
  return data;
}

bool Mesh::applyLightmapUvs(const std::shared_ptr<const LightmapUvs> &uvs) {
  if (!uvs || !isLoaded() || isSkinned())
    return false;
  if (m_lightmap) // the same ones, made by another bake (or read from another file)
    return m_lightmap == uvs || (m_lightmap->meshHash == uvs->meshHash && m_lightmap->uvs == uvs->uvs &&
                                 m_lightmap->vertices == uvs->vertices);
  return applyLightmapUvs(uvs, withLightmapUvs(readGeometry(), *uvs, m_submeshes, m_mtlMaterials));
}

bool Mesh::applyLightmapUvs(const std::shared_ptr<const LightmapUvs> &uvs, MeshData &&made) {
  if (!uvs || m_lightmap || !isLoaded() || isSkinned() || made.vertices.empty() ||
      made.vertices.size() != uvs->uvs.size() || !createGeometry(made, uvs->uvs))
    return false;
  m_lods = std::move(made.lods);
  m_lodLevels = made.lodLevels;
  m_lightmap = uvs;
  return true;
}

namespace {
std::atomic<int> maxLods{Mesh::kMaxLodLevels};
}

void Mesh::setLodLevels(int levels) { maxLods = std::clamp(levels, 0, kMaxLodLevels); }
int Mesh::lodLevels() { return maxLods; }

bool Mesh::remakeLods() {
  if (!isLoaded() || m_lodLevels == lodLevels())
    return false;
  m_lodLevels = lodLevels(); // whatever comes of it, it is not tried again every frame
  if (m_indexCount / 3 < kLodMinTriangles)
    return false; // it never has any
  MeshData data;
  MeshGeometry geometry = readGeometry();
  data.vertices = std::move(geometry.vertices);
  data.indices = std::move(geometry.indices);
  data.submeshes = m_submeshes;
  data.materials = m_mtlMaterials;
  data.animation = m_animation;
  data.skin = readSkin();
  if (data.vertices.empty() || data.indices.empty() || (m_skin && data.skin.empty()))
    return false;
  generateLods(data);

  if (!createGeometry(data, m_lightmap ? m_lightmap->uvs : std::vector<glm::vec2>()))
    return false; // it keeps the levels it had
  m_lodLevels = data.lodLevels;
  m_lods = std::move(data.lods);
  return true;
}

// A cached mesh has the levels that were asked for when it was written
void Mesh::refreshLods(const std::string &file, MeshData &data) {
  if (data.lodLevels == lodLevels())
    return;
  data.indices.resize(baseIndexCount(data));
  generateLods(data);
  MeshCache::write(file, data);
}

std::string Mesh::embeddedImageKey(const std::string &file, size_t image) {
  return FileCache::canonicalKey(file) + "#image" + std::to_string(image);
}

bool Mesh::loadCachedImages(const std::string &file, MeshData &data) {
  for (size_t i = 0; i < data.images.size(); ++i) {
    DecodedImage &image = data.images[i];
    if (!image.none && !TextureProcessing::loadCached(embeddedImageKey(file, i), file, image.kind, image))
      return false;
  }
  return true;
}

void Mesh::generateTangents(MeshData &data) {
  std::vector<Vertex> &vertices = data.vertices;
  bool missing = false;
  for (const Vertex &vertex : vertices)
    missing = missing || vertex.tangent == glm::vec4(0.0f);
  if (!missing)
    return;

  // Per vertex, the sum of the +u (tangents) and +v (bitangents) directions of the triangles around it
  std::vector<glm::vec3> tangents(vertices.size(), glm::vec3(0.0f));
  std::vector<glm::vec3> bitangents(vertices.size(), glm::vec3(0.0f));
  for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
    const uint32_t ia = data.indices[i], ib = data.indices[i + 1], ic = data.indices[i + 2];
    const Vertex &a = vertices[ia], &b = vertices[ib], &c = vertices[ic];
    const glm::vec3 edge1 = b.position - a.position, edge2 = c.position - a.position;
    const glm::vec2 uv1 = b.texCoord - a.texCoord;
    const glm::vec2 uv2 = c.texCoord - a.texCoord;
    const float determinant = uv1.x * uv2.y - uv2.x * uv1.y;
    if (std::abs(determinant) < 1e-12f)
      continue; // no UV area: says nothing about directions
    const float r = 1.0f / determinant;
    const glm::vec3 tangent = (edge1 * uv2.y - edge2 * uv1.y) * r;
    const glm::vec3 bitangent = (edge2 * uv1.x - edge1 * uv2.x) * r;
    for (uint32_t index : {ia, ib, ic}) {
      tangents[index] += tangent;
      bitangents[index] += bitangent;
    }
  }

  for (size_t i = 0; i < vertices.size(); ++i) {
    Vertex &vertex = vertices[i];
    if (vertex.tangent != glm::vec4(0.0f))
      continue; // read from the file
    const glm::vec3 normal = vertex.normal;
    // Made perpendicular to the normal (Gram-Schmidt); without UVs, any perpendicular direction will do
    glm::vec3 tangent = tangents[i] - normal * glm::dot(normal, tangents[i]);
    if (glm::dot(tangent, tangent) < 1e-12f)
      tangent = glm::cross(normal, std::abs(normal.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
    tangent = glm::normalize(tangent);
    const float handedness = glm::dot(glm::cross(normal, tangent), bitangents[i]) < 0.0f ? -1.0f : 1.0f;
    vertex.tangent = glm::vec4(tangent, handedness);
  }
}

void Mesh::layoutParts(std::vector<PendingPart> &parts, MeshData &data) {
  // Materials in order of first use, so the layout is deterministic and follows the file
  std::vector<int> materialOrder;
  for (const auto &part : parts)
    if (std::find(materialOrder.begin(), materialOrder.end(), part.materialIndex) == materialOrder.end())
      materialOrder.push_back(part.materialIndex);

  size_t total = 0;
  for (const auto &part : parts)
    total += part.indices.size();
  data.indices.clear();
  data.indices.reserve(total);

  data.submeshes.assign(parts.size(), Submesh{});
  for (int material : materialOrder) {
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].materialIndex != material)
        continue;
      data.submeshes[i] = {static_cast<uint32_t>(data.indices.size()), static_cast<uint32_t>(parts[i].indices.size()),
                           parts[i].materialIndex, std::move(parts[i].name)};
      data.indices.insert(data.indices.end(), parts[i].indices.begin(), parts[i].indices.end());
    }
  }
}

uint32_t Mesh::baseIndexCount(const MeshData &data) {
  return data.lods.empty() ? static_cast<uint32_t>(data.indices.size()) : data.lods.front().range.start;
}

IndexRange Mesh::partRange(uint32_t part, int level) const {
  if (level <= 0 || m_lods.empty())
    return {m_submeshes[part].indexStart, m_submeshes[part].indexCount};
  return m_lods[std::min(static_cast<size_t>(level), m_lods.size()) - 1].parts[part];
}

IndexRange Mesh::lodRange(int level) const {
  if (level <= 0 || m_lods.empty())
    return {0, m_indexCount};
  return m_lods[std::min(static_cast<size_t>(level), m_lods.size()) - 1].range;
}

int Mesh::lodLevelAt(uint32_t firstIndex) const {
  int level = 0;
  while (level + 1 < lodCount() && firstIndex >= lodRange(level + 1).start)
    ++level;
  return level;
}

float Mesh::lodError(int level) const {
  if (level <= 0 || m_lods.empty())
    return 0.0f;
  return m_lods[std::min(static_cast<size_t>(level), m_lods.size()) - 1].error;
}

namespace {
// Parts smaller than this are not simplified (the levels keep them as they are): there is little to save
constexpr uint32_t kLodMinPartTriangles = 24;
// A level is kept only if it has at most this share of the triangles of the one before
constexpr float kLodMaxShare = 0.75f;
// The most each level's surface may stray from the original, as a share of the mesh's bounding box diagonal: a part
// that cannot be halved within it is simplified as far as it allows, and the level is kept if it saves enough overall
// The first ones are tiny (6 mm on a house of 20 m), so a detailed mesh is drawn lighter from close by: a dense one
// often halves within them, and what a level strays decides how near it may be drawn.
constexpr float kLodErrors[Mesh::kMaxLodLevels] = {0.0003f, 0.0007f, 0.0015f, 0.003f, 0.008f, 0.02f, 0.04f};
// What simplification weighs besides position (the unit is the part's extent): normals and texture coordinates keep
// shading and seams, and a skinned mesh's anchor (below) keeps it from collapsing across distant joints
constexpr float kNormalWeight = 0.5f;
constexpr float kUvWeight = 1.0f;
constexpr float kSkinWeight = 1.0f;

// The leaves of a tree, and whatever else is many separate cards with a picture cut out of them. Taking triangles from
// a card would only tear it, so a level draws fewer of them, each larger, which covers as much.
struct Cards {
  // How much larger they get, a level after another
  static constexpr float kGrowth[] = {1.25f, 1.6f, 2.1f, 2.8f};
  struct Card {
    std::vector<uint32_t> indices;
    glm::vec3 center{0.0f};
    float reach = 0.0f; // how far from its center it goes
    float area = 0.0f;
  };
  std::vector<Card> cards; // in the order they are kept: the first of them, however many, are spread all over
  float reach = 0.0f;      // of the one in the middle by size
  float area = 0.0f;
  int step = -1; // of kGrowth: what the last level kept has
  std::vector<uint32_t> made[std::size(kGrowth)];
};
// What of a card's growth counts as straying from the shape: among the others, where one ends is not told
constexpr float kCardError = 0.35f;
constexpr size_t kMinCards = 48;
constexpr float kLeastSpread = 0.002f; // of the ways they face: 1/27 when evenly all, 0 when on a plane

Cards cardsOf(const MeshData &data, const Submesh &part) {
  Cards result;
  const uint32_t *indices = data.indices.data() + part.indexStart;
  std::unordered_map<uint32_t, uint32_t> group; // the vertices that triangles join
  const auto find = [&](uint32_t vertex) {
    uint32_t root = group.try_emplace(vertex, vertex).first->second;
    while (group[root] != root)
      root = group[root];
    for (uint32_t at = vertex; at != root;) {
      uint32_t &up = group[at];
      at = up;
      up = root;
    }
    return root;
  };
  for (uint32_t i = 0; i + 2 < part.indexCount; i += 3) {
    const uint32_t root = find(indices[i]);
    group[find(indices[i + 1])] = root;
    group[find(indices[i + 2])] = root;
  }
  // Two in the same place are one: the sides of a leaf when each is drawn on its own, or two that cross. Taken apart, a
  // level could keep the fronts alone.
  std::unordered_map<uint32_t, std::pair<glm::vec3, glm::vec3>> bounds;
  for (uint32_t i = 0; i < part.indexCount; ++i) {
    const glm::vec3 &at = data.vertices[indices[i]].position;
    const auto [it, added] = bounds.try_emplace(find(indices[i]), at, at);
    it->second = {glm::min(it->second.first, at), glm::max(it->second.second, at)};
  }
  std::map<std::array<float, 3>, uint32_t> centers;
  for (uint32_t i = 0; i + 2 < part.indexCount; i += 3)
    if (const uint32_t root = find(indices[i]); bounds.count(root)) {
      const glm::vec3 center = (bounds[root].first + bounds[root].second) * 0.5f;
      bounds.erase(root);
      if (const auto [it, added] = centers.try_emplace({center.x, center.y, center.z}, root); !added)
        group[root] = find(it->second);
    }

  std::unordered_map<uint32_t, size_t> cardOf;
  std::vector<Cards::Card> cards;
  for (uint32_t i = 0; i + 2 < part.indexCount; i += 3) {
    const auto [it, added] = cardOf.try_emplace(find(indices[i]), cards.size());
    if (added)
      cards.emplace_back();
    cards[it->second].indices.insert(cards[it->second].indices.end(), indices + i, indices + i + 3);
  }
  if (cards.size() < kMinCards)
    return result;

  glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
  glm::mat3 ways(0.0f); // which ways they face, by area
  std::vector<float> reaches;
  for (Cards::Card &card : cards) {
    glm::vec3 from(std::numeric_limits<float>::max()), to(-std::numeric_limits<float>::max());
    for (size_t i = 0; i < card.indices.size(); i += 3) {
      const glm::vec3 &a = data.vertices[card.indices[i]].position, &b = data.vertices[card.indices[i + 1]].position,
                      &c = data.vertices[card.indices[i + 2]].position;
      from = glm::min(from, glm::min(a, glm::min(b, c)));
      to = glm::max(to, glm::max(a, glm::max(b, c)));
      const glm::vec3 across = glm::cross(b - a, c - a);
      const float twice = glm::length(across);
      card.area += 0.5f * twice;
      if (twice > 0.0f)
        ways += glm::outerProduct(across, across) / twice;
    }
    card.center = (from + to) * 0.5f;
    card.reach = glm::length(to - from) * 0.5f;
    result.area += card.area;
    reaches.push_back(card.reach);
    low = glm::min(low, card.center);
    high = glm::max(high, card.center);
  }
  std::nth_element(reaches.begin(), reaches.begin() + reaches.size() / 2, reaches.end());
  result.reach = reaches[reaches.size() / 2];
  // One that is much of the whole (a net, a hedge in one piece) is not one among many
  const bool large =
      std::any_of(cards.begin(), cards.end(), [&](const Cards::Card &card) { return card.area > 0.1f * result.area; });
  // Leaves face all ways. Panels in a row, or all upright, are a fence or a shelf: one gone would be missed.
  const float all = ways[0][0] + ways[1][1] + ways[2][2];
  const bool ordered = !(glm::determinant(ways) > kLeastSpread * all * all * all);
  if (large || ordered || !(result.reach > 0.0f) || !(result.area > 0.0f) || !std::isfinite(result.area)) {
    return result; // no cards
  }

  // Next to each other along a curve that fills the space (the bits of the three coordinates in turns), then taken from
  // it as far apart as can be (the place's bits backwards)
  std::vector<std::pair<uint64_t, size_t>> along;
  const glm::vec3 extent = glm::max(high - low, glm::vec3(1e-6f));
  for (size_t i = 0; i < cards.size(); ++i) {
    const glm::uvec3 at = glm::uvec3((cards[i].center - low) / extent * 1023.0f);
    uint64_t place = 0;
    for (int bit = 9; bit >= 0; --bit)
      place = place << 3 | (at.x >> bit & 1u) << 2 | (at.y >> bit & 1u) << 1 | (at.z >> bit & 1u);
    along.push_back({place, i});
  }
  std::sort(along.begin(), along.end());
  int bits = 1;
  while (size_t(1) << bits < cards.size())
    ++bits;
  for (size_t backwards = 0; backwards < size_t(1) << bits; ++backwards) {
    size_t place = 0;
    for (int bit = 0; bit < bits; ++bit)
      place |= (backwards >> bit & 1) << (bits - 1 - bit);
    if (place < along.size())
      result.cards.push_back(std::move(cards[along[place].second]));
  }
  return result;
}

// The cards of a step, as indices, with the vertices they add to `data`
const std::vector<uint32_t> &fewerCards(MeshData &data, Cards &all, int step) {
  std::vector<uint32_t> &indices = all.made[step];
  if (!indices.empty())
    return indices;
  const float share = 1.0f / (Cards::kGrowth[step] * Cards::kGrowth[step]);
  const size_t count = std::max<size_t>(1, static_cast<size_t>(static_cast<float>(all.cards.size()) * share));
  float area = 0.0f;
  for (size_t i = 0; i < count; ++i)
    area += all.cards[i].area;
  const float growth = std::min(std::sqrt(all.area / std::max(area, all.area * 0.01f)), Cards::kGrowth[step] * 1.25f);
  std::unordered_map<uint32_t, uint32_t> added;
  for (size_t i = 0; i < count; ++i) {
    const Cards::Card &card = all.cards[i];
    added.clear();
    for (uint32_t index : card.indices) {
      const uint32_t next = static_cast<uint32_t>(data.vertices.size() + data.lodVertices.size());
      const auto [it, isNew] = added.try_emplace(index, next);
      if (isNew)
        data.lodVertices.push_back({index, card.center + (data.vertices[index].position - card.center) * growth});
      indices.push_back(it->second);
    }
  }
  return indices;
}
} // namespace

void Mesh::generateLods(MeshData &data) {
  data.lods.clear();
  data.lodVertices.clear();
  data.lodLevels = lodLevels();
  const uint32_t base = static_cast<uint32_t>(data.indices.size());
  if (data.submeshes.empty() || base / 3 < kLodMinTriangles || data.lodLevels == 0)
    return;
  const size_t vertexCount = data.vertices.size();

  glm::vec3 low = data.vertices.front().position, high = low;
  for (const Vertex &vertex : data.vertices) {
    low = glm::min(low, vertex.position);
    high = glm::max(high, vertex.position);
  }
  const float diagonal = glm::length(high - low);
  if (!(diagonal > 0.0f))
    return;

  // What simplification weighs besides position, per vertex: the normal and the texture coordinates, then for a skinned
  // mesh the weighted average of its joints' rest positions. Two vertices bound to joints far apart then differ in
  // that, so a limb is not drawn into its neighbor (it does not know the joints' indices or the exact weights: a
  // blend of unrelated joints that averages to the same point is not told apart).
  const bool skinned = data.animation && data.skin.size() == vertexCount;
  const size_t attributeCount = skinned ? 8 : 5;
  std::vector<float> attributes(vertexCount * attributeCount);
  std::vector<glm::vec3> jointOrigins;
  if (skinned) {
    const MeshAnimation &animation = *data.animation;
    const size_t joints = std::min(animation.restJointMatrices.size(), animation.skeleton.inverseBind.size());
    jointOrigins.resize(joints);
    for (size_t j = 0; j < joints; ++j)
      jointOrigins[j] =
          glm::vec3((animation.restJointMatrices[j] * glm::inverse(animation.skeleton.inverseBind[j]))[3]);
  }
  for (size_t i = 0; i < vertexCount; ++i) {
    float *out = &attributes[i * attributeCount];
    const Vertex &vertex = data.vertices[i];
    out[0] = vertex.normal.x;
    out[1] = vertex.normal.y;
    out[2] = vertex.normal.z;
    out[3] = vertex.texCoord.x;
    out[4] = vertex.texCoord.y;
    if (skinned) {
      glm::vec3 anchor(0.0f);
      for (int k = 0; k < 4; ++k) {
        const size_t joint = static_cast<size_t>(data.skin[i].joints[k]);
        if (data.skin[i].weights[k] > 0.0f && joint < jointOrigins.size())
          anchor += jointOrigins[joint] * data.skin[i].weights[k];
      }
      out[5] = anchor.x;
      out[6] = anchor.y;
      out[7] = anchor.z;
    }
  }
  std::vector<float> weights = {kNormalWeight, kNormalWeight, kNormalWeight, kUvWeight, kUvWeight};
  if (skinned)
    weights.insert(weights.end(), {kSkinWeight, kSkinWeight, kSkinWeight});

  // Parts in index-buffer order, so each level's parts are contiguous in the same order and can still be merged
  std::vector<uint32_t> order(data.submeshes.size());
  for (uint32_t i = 0; i < order.size(); ++i)
    order[i] = i;
  std::sort(order.begin(), order.end(),
            [&](uint32_t a, uint32_t b) { return data.submeshes[a].indexStart < data.submeshes[b].indexStart; });

  // Per part: what the level before has, and how far its surface already is from the original
  std::vector<IndexRange> previous(data.submeshes.size());
  for (size_t i = 0; i < previous.size(); ++i)
    previous[i] = {data.submeshes[i].indexStart, data.submeshes[i].indexCount};
  std::vector<float> partError(data.submeshes.size(), 0.0f);
  uint32_t previousTriangles = base / 3;

  std::vector<Cards> cards(data.submeshes.size()); // of the cut-out parts
  for (size_t part = 0; part < cards.size(); ++part) {
    const int material = data.submeshes[part].materialIndex;
    if (material >= 0 && static_cast<size_t>(material) < data.materials.size() &&
        data.materials[static_cast<size_t>(material)].alphaMode == AlphaMode::Mask)
      cards[part] = cardsOf(data, data.submeshes[part]);
  }

  std::vector<uint32_t> input, output;
  // Fewer levels than there are limits: spread over them, each with more to take away. A limit too tight to save enough
  // gives its place to the next.
  const auto placed = [&](size_t level) {
    return static_cast<int>((2 * level + 1) * kMaxLodLevels / (2 * static_cast<size_t>(data.lodLevels)));
  };
  int reached = -1, kept = -1; // the last limit tried, and the last that gave a level
  while (static_cast<int>(data.lods.size()) < data.lodLevels) {
    const int limit = std::max(reached + 1, placed(data.lods.size()));
    if (limit >= kMaxLodLevels)
      break;
    // With every limit in use each level halves the one before; with fewer, one takes over from the limits it skips
    const int halvings = limit - (data.lodLevels == kMaxLodLevels ? reached : kept);
    reached = limit;
    MeshLod lod;
    lod.parts.resize(data.submeshes.size());
    std::vector<uint32_t> indices;
    std::vector<float> errors = partError;
    std::vector<int> steps(cards.size(), -1);
    for (uint32_t part : order) {
      const IndexRange from = previous[part];
      input.assign(data.indices.begin() + from.start, data.indices.begin() + from.start + from.count);
      size_t left = input.size();
      const float budget = kLodErrors[limit] * diagonal - partError[part];
      // Nothing of what has a picture cut out of it can be simplified but how many of them there are
      const int material = data.submeshes[part].materialIndex;
      const bool cutOut = material >= 0 && static_cast<size_t>(material) < data.materials.size() &&
                          data.materials[static_cast<size_t>(material)].alphaMode == AlphaMode::Mask;
      if (Cards &leaves = cards[part]; !leaves.cards.empty()) {
        const auto strays = [&](int step) { return kCardError * leaves.reach * (Cards::kGrowth[step] - 1.0f); };
        int step = leaves.step;
        while (step + 1 < static_cast<int>(std::size(Cards::kGrowth)) &&
               strays(step + 1) <= kLodErrors[limit] * diagonal)
          ++step;
        steps[part] = step;
        if (step > leaves.step) {
          input = fewerCards(data, leaves, step);
          left = input.size();
          errors[part] = strays(step);
        }
      } else if (from.count / 3 >= kLodMinPartTriangles && budget > 0.0f && !cutOut) {
        output.resize(input.size());
        // The part's border stays where it is, which keeps the parts that touch it from opening cracks between them;
        // the input is a small share of the vertices, and the error limit and result are in model units
        float error = 0.0f;
        const size_t target = std::max<size_t>(3, (input.size() >> halvings) / 3 * 3);
        const unsigned int options =
            meshopt_SimplifyLockBorder | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;
        auto simplify = [&](unsigned int extra) {
          return meshopt_simplifyWithAttributes(output.data(), input.data(), input.size(), &data.vertices[0].position.x,
                                                vertexCount, sizeof(Vertex), attributes.data(),
                                                attributeCount * sizeof(float), weights.data(), attributeCount, nullptr,
                                                target, budget, options | extra, &error);
        };
        left = simplify(0);
        // Flat-shaded or heavily split meshes (every triangle with its own vertices and normals) are all attribute
        // seams, which the simplifier will not collapse across: let it, the attribute error still counts
        if (left > input.size() * 9 / 10)
          left = simplify(meshopt_SimplifyPermissive);
        if (left < input.size()) {
          errors[part] = partError[part] + error; // errors add up through the levels: an upper bound
          input.swap(output);
        } else {
          left = input.size(); // nothing could be removed: the part stays as it was
        }
      }
      lod.parts[part] = {static_cast<uint32_t>(indices.size()), static_cast<uint32_t>(left)}; // moved below
      indices.insert(indices.end(), input.begin(), input.begin() + left);
    }

    lod.triangles = static_cast<uint32_t>(indices.size() / 3);
    lod.error = *std::max_element(errors.begin(), errors.end());
    if (lod.triangles > static_cast<uint32_t>(previousTriangles * kLodMaxShare))
      continue; // the next one may stray further
    // It strays no further than the one before, which is then never the one to draw
    if (!data.lods.empty() && lod.error <= data.lods.back().error) {
      data.indices.resize(data.lods.back().range.start);
      data.lods.pop_back();
    }

    // The level goes after everything so far; its parts were placed from the start of its own indices
    const uint32_t start = static_cast<uint32_t>(data.indices.size());
    for (IndexRange &range : lod.parts)
      range.start += start;
    lod.range = {start, static_cast<uint32_t>(indices.size())};
    data.indices.insert(data.indices.end(), indices.begin(), indices.end());
    previous = lod.parts;
    partError = std::move(errors);
    previousTriangles = lod.triangles;
    for (size_t part = 0; part < cards.size(); ++part)
      cards[part].step = std::max(cards[part].step, steps[part]);
    data.lods.push_back(std::move(lod));
    kept = limit;
  }
}

int Mesh::findSubmesh(std::string_view name) const {
  for (size_t i = 0; i < m_submeshes.size(); ++i)
    if (m_submeshes[i].name == name)
      return static_cast<int>(i);
  return -1;
}

void Mesh::buildCollisionGeometry(MeshData &data, const std::vector<glm::vec3> &positions) {
  // Welds vertices that share a position, by their exact bits
  struct PositionHash {
    size_t operator()(const glm::vec3 &p) const {
      uint32_t bits[3];
      std::memcpy(bits, &p, sizeof(bits));
      return (static_cast<size_t>(bits[0]) * 73856093u) ^ (static_cast<size_t>(bits[1]) * 19349663u) ^
             (static_cast<size_t>(bits[2]) * 83492791u);
    }
  };
  std::unordered_map<glm::vec3, uint32_t, PositionHash> welded;
  welded.reserve(positions.size());
  std::vector<uint32_t> remap(positions.size());
  data.collisionVertices.clear();
  for (size_t i = 0; i < positions.size(); ++i) {
    auto [it, added] = welded.try_emplace(positions[i], static_cast<uint32_t>(data.collisionVertices.size()));
    if (added)
      data.collisionVertices.push_back(positions[i]);
    remap[i] = it->second;
  }
  data.collisionIndices.clear();
  data.collisionSubmeshes.clear();
  const size_t indexCount = baseIndexCount(data); // the simplified levels are not geometry to hit
  data.collisionIndices.reserve(indexCount);
  data.collisionSubmeshes.reserve(indexCount / 3);
  // Map each triangle's index position to its submesh (submeshes may not be in indexStart order)
  struct SubRange {
    uint32_t start;
    uint32_t end;
    int submesh;
  };
  std::vector<SubRange> ranges;
  ranges.reserve(data.submeshes.size());
  for (size_t s = 0; s < data.submeshes.size(); ++s)
    ranges.push_back({data.submeshes[s].indexStart, data.submeshes[s].indexStart + data.submeshes[s].indexCount,
                      static_cast<int>(s)});
  std::sort(ranges.begin(), ranges.end(), [](const SubRange &x, const SubRange &y) { return x.start < y.start; });
  size_t r = 0;
  for (size_t i = 0; i + 2 < indexCount; i += 3) {
    while (r < ranges.size() && i >= ranges[r].end)
      ++r;
    const int submesh = (r < ranges.size() && i >= ranges[r].start) ? ranges[r].submesh : -1;
    const uint32_t a = remap[data.indices[i]], b = remap[data.indices[i + 1]], c = remap[data.indices[i + 2]];
    if (a != b && b != c && a != c) { // degenerate triangles have no surface to hit
      data.collisionIndices.insert(data.collisionIndices.end(), {a, b, c});
      data.collisionSubmeshes.push_back(submesh);
    }
  }
  data.collisionBlocks = CollisionBlocks(data.collisionVertices, data.collisionIndices);
}

void Mesh::resetMesh() {
  for (gpu::OwnedBuffer *buffer : {&m_vertices, &m_indices, &m_skin, &m_lightmapUvs, &m_edges})
    buffer->reset();
  m_lightmap.reset();
  m_animation.reset();
  m_lods.clear();
  m_collisionVertices.clear();
  m_collisionIndices.clear();
  m_collisionSubmeshes.clear();
  m_collisionBlocks = {};
  m_innerBlocks = {};
  m_collisionId = 0;
  m_submeshes.clear();
  m_mtlMaterials.clear();
  m_drawOrder.clear();
}
