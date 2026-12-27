#include "components/terrainData.h"
#include "components/terrain.h"
#include "foundation/logger.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stb_image/stb_image.h>

namespace {
std::atomic<uint64_t> g_edits{0};

constexpr char kMagic[4] = {'M', 'T', 'E', 'R'};
constexpr uint32_t kVersion = 1, kWithHoles = 2; // the second ends with a bit for each sample

// One value of a grid between its samples
template <typename Get> float between(Get get, float x, float z, int width, int height) {
  x = std::clamp(x, 0.0f, static_cast<float>(width - 1));
  z = std::clamp(z, 0.0f, static_cast<float>(height - 1));
  const int x0 = std::min(static_cast<int>(x), width - 1), z0 = std::min(static_cast<int>(z), height - 1);
  const int x1 = std::min(x0 + 1, width - 1), z1 = std::min(z0 + 1, height - 1);
  const float fx = x - x0, fz = z - z0;
  return glm::mix(glm::mix(get(x0, z0), get(x1, z0), fx), glm::mix(get(x0, z1), get(x1, z1), fx), fz);
}
} // namespace

TerrainData::TerrainData(int samplesPerSide) : samples(validSamples(samplesPerSide)) {
  heights.assign(static_cast<size_t>(samples) * samples, kFlat);
  weights.assign(heights.size(), glm::u8vec4(255, 0, 0, 0));
  touch();
}

int TerrainData::validSamples(int samplesPerSide) {
  int quads = kMinSamples - 1;
  while (quads * 2 + 1 <= kMaxSamples && quads * 3 / 2 < samplesPerSide - 1)
    quads *= 2;
  return quads + 1;
}

void TerrainData::touch(const glm::ivec4 &area) {
  previousEdit = edit;
  edit = ++g_edits;
  changed = glm::clamp(area, glm::ivec4(0), glm::ivec4(samples - 1));
  if (!holes.empty() && holes.size() != heights.size()) { // games fill it themselves
    LOG_W("[Terrain] %zu holes for %zu samples: there must be one for each, or none", holes.size(), heights.size());
    holes.resize(heights.size(), 0);
  }
}

void TerrainData::touch() {
  touch(glm::ivec4(0, 0, samples - 1, samples - 1));
  previousEdit = 0; // whatever one had, all of it is old
}

bool TerrainData::digs(const glm::vec2 &center, float radius, bool hole, const std::function<bool(size_t)> &each,
                       glm::ivec4 *area) const {
  if (!(radius > 0.0f) || !std::isfinite(center.x) || !std::isfinite(center.y) || (!hole && holes.empty()))
    return false;
  const float last = static_cast<float>(samples - 1);
  const glm::ivec2 nearest(glm::round(glm::clamp(center, -1.0f, last + 1.0f))); // beyond the sides stays beyond them
  const glm::ivec2 from = glm::min(glm::ivec2(glm::clamp(glm::ceil(center - radius), 0.0f, last)), nearest);
  const glm::ivec2 to = glm::max(glm::ivec2(glm::clamp(glm::floor(center + radius), 0.0f, last)), nearest);
  if (area)
    *area = glm::ivec4(from, to);
  bool any = false;
  for (int z = std::max(from.y, 0); z <= std::min(to.y, samples - 1); ++z)
    for (int x = std::max(from.x, 0); x <= std::min(to.x, samples - 1); ++x) {
      if (isHole(x, z) == hole || (glm::ivec2(x, z) != nearest && glm::distance(glm::vec2(x, z), center) > radius))
        continue;
      any = true;
      if (!each(at(x, z)))
        return true;
    }
  return any;
}

bool TerrainData::canDig(const glm::vec2 &center, float radius, bool hole) const {
  return digs(center, radius, hole, [](size_t) { return false; }, nullptr);
}

bool TerrainData::dig(const glm::vec2 &center, float radius, bool hole) {
  glm::ivec4 area(0);
  const auto change = [&](size_t sample) {
    if (holes.empty())
      holes.assign(heights.size(), 0);
    holes[sample] = hole ? 1 : 0;
    return true;
  };
  if (!digs(center, radius, hole, change, &area))
    return false;
  if (std::find(holes.begin(), holes.end(), uint8_t(1)) == holes.end())
    holes.clear();
  touch(area);
  return true;
}

bool TerrainData::isOpenAround(int x, int z, int quads) const {
  // In whole numbers: the square, and how far into it
  const int64_t px = static_cast<int64_t>(x) * (samples - 1), pz = static_cast<int64_t>(z) * (samples - 1);
  const int sx = static_cast<int>(px / quads), sz = static_cast<int>(pz / quads);
  const int64_t inX = px % quads, inZ = pz % quads;
  const auto open = [&](int cx, int cz, bool nextRow) {
    return cx < 0 || cz < 0 || cx >= samples - 1 || cz >= samples - 1 || isHalfOpen(cx, cz, nextRow);
  };
  if (inX == 0 && inZ == 0) // on a sample: the six around it
    return open(sx, sz, true) && open(sx, sz, false) && open(sx - 1, sz - 1, true) && open(sx - 1, sz - 1, false) &&
           open(sx - 1, sz, false) && open(sx, sz - 1, true);
  if (inX == 0) // on a side between two squares
    return open(sx, sz, true) && open(sx - 1, sz, false);
  if (inZ == 0)
    return open(sx, sz, false) && open(sx, sz - 1, true);
  return (inZ < inX || open(sx, sz, true)) && (inX < inZ || open(sx, sz, false));
}

void TerrainData::resample(int samplesPerSide) {
  TerrainData other(samplesPerSide);
  if (other.samples == samples)
    return;
  const float step = static_cast<float>(samples - 1) / (other.samples - 1);
  if (!holes.empty())
    other.holes.assign(other.heights.size(), 0);
  for (int z = 0; z < other.samples; ++z)
    for (int x = 0; x < other.samples; ++x) {
      other.heights[other.at(x, z)] = static_cast<uint16_t>(
          std::lround(between([&](int sx, int sz) { return static_cast<float>(heights[at(sx, sz)]); }, x * step,
                              z * step, samples, samples)));
      if (!holes.empty())
        other.holes[other.at(x, z)] = isOpenAround(x, z, other.samples - 1) ? 1 : 0;
      // The layers stay a whole 255 together: the first takes what the rounding leaves
      int rest = 255;
      glm::u8vec4 &weight = other.weights[other.at(x, z)];
      for (int layer = 3; layer >= 0; --layer) {
        const int value =
            layer == 0
                ? rest
                : std::min(rest, static_cast<int>(std::lround(between(
                                     [&](int sx, int sz) { return static_cast<float>(weights[at(sx, sz)][layer]); },
                                     x * step, z * step, samples, samples))));
        weight[layer] = static_cast<uint8_t>(value);
        rest -= value;
      }
    }
  samples = other.samples;
  heights = std::move(other.heights);
  weights = std::move(other.weights);
  if (std::count(other.holes.begin(), other.holes.end(), uint8_t(0)) == static_cast<ptrdiff_t>(other.holes.size()))
    other.holes.clear(); // too small for this many samples
  holes = std::move(other.holes);
  touch();
}

void TerrainData::setHeights(const std::vector<float> &image, int width, int height) {
  if (width < 2 || height < 2 || image.size() < static_cast<size_t>(width) * height)
    return;
  const float stepX = static_cast<float>(width - 1) / (samples - 1),
              stepZ = static_cast<float>(height - 1) / (samples - 1);
  for (int z = 0; z < samples; ++z)
    for (int x = 0; x < samples; ++x) {
      const float value = between([&](int sx, int sz) { return image[static_cast<size_t>(sz) * width + sx]; },
                                  x * stepX, z * stepZ, width, height);
      heights[at(x, z)] = static_cast<uint16_t>(std::lround(glm::clamp(value, 0.0f, 1.0f) * 65535.0f));
    }
  touch();
}

uint64_t TerrainData::contentHash() const {
  uint64_t hash = 1469598103934665603ull;
  for (uint16_t value : heights)
    hash = (hash ^ value) * 1099511628211ull;
  for (const glm::u8vec4 &weight : weights)
    hash =
        (hash ^ (weight.x | weight.y << 8 | weight.z << 16 | static_cast<uint32_t>(weight.w) << 24)) * 1099511628211ull;
  for (uint8_t hole : holes)
    hash = (hash ^ hole) * 1099511628211ull;
  return hash;
}

std::optional<TerrainData> TerrainData::read(const std::string &file) {
  std::ifstream in(file, std::ios::binary | std::ios::ate);
  if (!in) {
    LOG_W("[Terrain] Cannot open %s", file.c_str());
    return std::nullopt;
  }
  const auto size = static_cast<uint64_t>(in.tellg());
  in.seekg(0);
  char magic[4] = {};
  uint32_t version = 0, side = 0;
  in.read(magic, 4);
  in.read(reinterpret_cast<char *>(&version), 4);
  in.read(reinterpret_cast<char *>(&side), 4);
  if (!in || std::memcmp(magic, kMagic, 4) != 0 || (version != kVersion && version != kWithHoles) ||
      side < static_cast<uint32_t>(kMinSamples) || side > static_cast<uint32_t>(kMaxSamples) ||
      validSamples(static_cast<int>(side)) != static_cast<int>(side) ||
      size != 12 + static_cast<uint64_t>(side) * side * 6 +
                  (version == kWithHoles ? (static_cast<uint64_t>(side) * side + 7) / 8 : 0)) {
    LOG_W("[Terrain] %s is not a terrain file", file.c_str());
    return std::nullopt;
  }
  TerrainData data(static_cast<int>(side));
  in.read(reinterpret_cast<char *>(data.heights.data()), static_cast<std::streamsize>(data.heights.size() * 2));
  in.read(reinterpret_cast<char *>(data.weights.data()), static_cast<std::streamsize>(data.weights.size() * 4));
  if (version == kWithHoles) {
    std::vector<uint8_t> bits((data.heights.size() + 7) / 8);
    in.read(reinterpret_cast<char *>(bits.data()), static_cast<std::streamsize>(bits.size()));
    data.holes.resize(data.heights.size());
    for (size_t i = 0; i < data.holes.size(); ++i)
      data.holes[i] = (bits[i / 8] >> (i % 8)) & 1;
  }
  if (!in) {
    LOG_W("[Terrain] Cannot read %s", file.c_str());
    return std::nullopt;
  }
  return data;
}

bool TerrainData::write(const std::string &file) const {
  std::error_code error;
  std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
  const std::string temporary = file + ".tmp"; // a write cut short leaves the file that was there
  {
    std::ofstream out(temporary, std::ios::binary);
    const uint32_t side = static_cast<uint32_t>(samples), version = holes.empty() ? kVersion : kWithHoles;
    out.write(kMagic, 4);
    out.write(reinterpret_cast<const char *>(&version), 4);
    out.write(reinterpret_cast<const char *>(&side), 4);
    out.write(reinterpret_cast<const char *>(heights.data()), static_cast<std::streamsize>(heights.size() * 2));
    out.write(reinterpret_cast<const char *>(weights.data()), static_cast<std::streamsize>(weights.size() * 4));
    if (!holes.empty()) {
      std::vector<uint8_t> bits((holes.size() + 7) / 8, 0);
      for (size_t i = 0; i < holes.size(); ++i)
        bits[i / 8] = static_cast<uint8_t>(bits[i / 8] | (holes[i] ? 1 << (i % 8) : 0));
      out.write(reinterpret_cast<const char *>(bits.data()), static_cast<std::streamsize>(bits.size()));
    }
    out.flush();
    if (!out) {
      LOG_E("[Terrain] Cannot write %s", file.c_str());
      return false;
    }
  }
  std::filesystem::rename(temporary, file, error);
  if (error) {
    LOG_E("[Terrain] Cannot write %s: %s", file.c_str(), error.message().c_str());
    return false;
  }
  return true;
}

bool TerrainData::importHeightmap(const std::string &file) {
  std::string extension = std::filesystem::path(file).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  std::vector<float> image;
  int width = 0, height = 0;
  if (extension == ".r16" || extension == ".raw") {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const auto bytes = in ? static_cast<uint64_t>(in.tellg()) : 0;
    width = height = static_cast<int>(std::lround(std::sqrt(static_cast<double>(bytes / 2))));
    if (width < 2 || width > 16384 || static_cast<uint64_t>(width) * width * 2 != bytes) {
      LOG_W("[Terrain] %s is not a square 16-bit heightmap", file.c_str());
      return false;
    }
    std::vector<uint16_t> values(static_cast<size_t>(width) * width);
    in.seekg(0);
    in.read(reinterpret_cast<char *>(values.data()), static_cast<std::streamsize>(bytes));
    for (uint16_t value : values)
      image.push_back(value / 65535.0f);
  } else {
    int channels = 0;
    stbi_set_flip_vertically_on_load_thread(0);
    stbi_us *pixels = stbi_load_16(file.c_str(), &width, &height, &channels, 1);
    if (!pixels) {
      LOG_W("[Terrain] Cannot read the heightmap %s: %s", file.c_str(), stbi_failure_reason());
      return false;
    }
    for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
      image.push_back(pixels[i] / 65535.0f);
    stbi_image_free(pixels);
    if (width < 2 || height < 2)
      return false;
  }
  setHeights(image, width, height);
  return true;
}

namespace terrain {
namespace {
// The place in samples, or nothing beyond the sides
std::optional<glm::vec2> sampleOf(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  if (!terrain.data || !(terrain.size > 0.0f))
    return std::nullopt;
  const float last = static_cast<float>(terrain.data->samples - 1);
  const glm::vec2 place((x - origin.x) / terrain.size * last + last * 0.5f,
                        (z - origin.z) / terrain.size * last + last * 0.5f);
  if (!(place.x >= 0.0f && place.y >= 0.0f && place.x <= last && place.y <= last))
    return std::nullopt;
  return place;
}

float groundAt(const Terrain &terrain, const glm::vec2 &place) {
  const TerrainData &data = *terrain.data;
  return between([&](int x, int z) { return static_cast<float>(data.heights[data.at(x, z)]) - TerrainData::kFlat; },
                 place.x, place.y, data.samples, data.samples) /
         65535.0f * terrain.height;
}

bool openAt(const TerrainData &data, const glm::vec2 &place) {
  if (data.holes.empty())
    return false;
  const int x = std::min(static_cast<int>(place.x), data.samples - 2),
            z = std::min(static_cast<int>(place.y), data.samples - 2);
  return data.isHalfOpen(x, z, place.y - z >= place.x - x);
}
} // namespace

std::optional<float> heightAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  const auto place = sampleOf(terrain, origin, x, z);
  if (!place || openAt(*terrain.data, *place))
    return std::nullopt;
  return origin.y + groundAt(terrain, *place);
}

bool isHoleAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  const auto place = sampleOf(terrain, origin, x, z);
  return place && openAt(*terrain.data, *place);
}

std::optional<float> filledHeightAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  const auto place = sampleOf(terrain, origin, x, z);
  if (!place)
    return std::nullopt;
  return origin.y + groundAt(terrain, *place);
}

glm::vec3 normalAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  const auto place = sampleOf(terrain, origin, x, z);
  if (!place)
    return glm::vec3(0.0f, 1.0f, 0.0f);
  const float left = groundAt(terrain, *place - glm::vec2(1, 0)), right = groundAt(terrain, *place + glm::vec2(1, 0));
  const float back = groundAt(terrain, *place - glm::vec2(0, 1)), front = groundAt(terrain, *place + glm::vec2(0, 1));
  return glm::normalize(glm::vec3(left - right, 2.0f * terrain.spacing(), back - front));
}

int layerAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z) {
  const auto place = sampleOf(terrain, origin, x, z);
  if (!place)
    return -1;
  const TerrainData &data = *terrain.data;
  const glm::u8vec4 &weight =
      data.weights[data.at(static_cast<int>(std::lround(place->x)), static_cast<int>(std::lround(place->y)))];
  int most = 0;
  for (int layer = 1; layer < 4; ++layer)
    if (weight[layer] > weight[most])
      most = layer;
  return most;
}

std::optional<Hit> raycast(const Terrain &terrain, const glm::vec3 &origin, const glm::vec3 &from,
                           const glm::vec3 &direction, float maxDistance, bool filled) {
  const float length = glm::length(direction);
  if (!terrain.data || !(length > 1e-6f) || !(terrain.size > 0.0f))
    return std::nullopt;
  const glm::vec3 ray = direction / length;
  // The part of the ray in the ground's box
  const glm::vec3 half(terrain.size * 0.5f, terrain.height * 0.5f + 0.01f, terrain.size * 0.5f);
  float start = 0.0f, end = maxDistance;
  for (int axis = 0; axis < 3; ++axis) {
    const float offset = from[axis] - origin[axis];
    if (std::abs(ray[axis]) < 1e-8f) {
      if (std::abs(offset) > half[axis])
        return std::nullopt;
      continue;
    }
    const float a = (-half[axis] - offset) / ray[axis], b = (half[axis] - offset) / ray[axis];
    start = std::max(start, std::min(a, b));
    end = std::min(end, std::max(a, b));
  }
  if (!(start <= end))
    return std::nullopt;
  // A little in from the box's sides, where rounding would say it is outside
  const auto above = [&](float t) {
    const glm::vec3 point = from + ray * t;
    const float edge = terrain.size * 0.5f * (1.0f - 1e-5f);
    const auto ground = filledHeightAt(terrain, origin, origin.x + glm::clamp(point.x - origin.x, -edge, edge),
                                       origin.z + glm::clamp(point.z - origin.z, -edge, edge));
    return point.y - ground.value_or(point.y);
  };
  // In steps of half a square across the ground
  const float across = glm::length(glm::vec2(ray.x, ray.z));
  const float step = std::max(terrain.spacing() * 0.5f / std::max(across, 1e-3f), 1e-3f);
  float before = start, gapBefore = above(start);
  while (before < end) {
    const float now = std::min(before + std::min(step, end - start + 1e-3f), end);
    const float gapNow = above(now);
    // From above alone: what is under the ground, or went down a hole, may come out again
    if (gapBefore >= 0.0f && (gapNow < 0.0f || (now >= end && gapNow <= 1e-4f))) {
      float low = before, high = now;
      for (int i = 0; i < 24; ++i) {
        const float middle = (low + high) * 0.5f;
        (above(middle) < 0.0f ? high : low) = middle;
      }
      const glm::vec3 point = from + ray * high;
      if (filled || !isHoleAt(terrain, origin, point.x, point.z))
        return Hit{point, normalAt(terrain, origin, point.x, point.z), high};
    }
    if (now >= end)
      break;
    before = now;
    gapBefore = gapNow;
  }
  return std::nullopt;
}
} // namespace terrain
