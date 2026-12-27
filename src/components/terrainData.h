#pragma once
// The heights, the paint and the holes of a Terrain, its file, and questions about the ground. No GPU; any thread that
// has it alone.

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>
#include <optional>
#include <string>
#include <vector>

struct Terrain;

struct TerrainData {
  static constexpr int kMinSamples = 33, kMaxSamples = 2049;
  static constexpr uint16_t kFlat = 32768; // the height that is the entity's own

  explicit TerrainData(int samplesPerSide = 257);

  int samples;                      // along each side: a power of two, plus one
  std::vector<uint16_t> heights;    // by row (z), then x; kFlat + meters / Terrain::height * 65535
  std::vector<glm::u8vec4> weights; // how much of each layer, adding up to 255
  // Where there is no ground, for the way into a cave: 1 for each sample that no triangle may touch. Empty when there
  // are none. Everything that asks about the ground goes by it; a square is halved from its first corner to its last.
  std::vector<uint8_t> holes;

  // Changes: each has a number of its own, so whoever holds a copy (the GPU, the physics) knows that it is old. The
  // last one's place, for those that have the one before.
  uint64_t edit = 0, previousEdit = 0;
  glm::ivec4 changed{0}; // first x and z, last x and z
  bool busy = false;     // a stroke of the brush is going on: more changes to come

  // A change of these samples (clamped); all of them
  void touch(const glm::ivec4 &area);
  void touch();

  size_t at(int x, int z) const { return static_cast<size_t>(z) * samples + x; }
  bool isHole(int x, int z) const { return !holes.empty() && holes[at(x, z)] != 0; }
  // Whether a half of the square that begins at a sample is missing: the one toward its next row, or its next column
  bool isHalfOpen(int x, int z, bool nextRow) const {
    return !holes.empty() && (isHole(x, z) || isHole(x + 1, z + 1) || (nextRow ? isHole(x, z + 1) : isHole(x + 1, z)));
  }
  // Makes a hole of a circle, or closes the ones in it: every sample in it, and the one nearest to its middle however
  // small it is. In samples. Whether it changed anything.
  bool dig(const glm::vec2 &center, float radius, bool hole = true);
  bool canDig(const glm::vec2 &center, float radius, bool hole = true) const; // whether it would change anything
  // Whether every triangle that touches a point is missing: that of a sample of a grid of so many quads to a side. With
  // more of them, the holes made of these samples are the same shape.
  bool isOpenAround(int x, int z, int quads) const;
  // The same ground with another number of samples (the nearest power of two, plus one)
  void resample(int samplesPerSide);
  // The heights from 0 (lowest) to 1 of an image of any size, stretched over the ground
  void setHeights(const std::vector<float> &image, int width, int height);
  // A number for what the heights and the paint are, the same in every run
  uint64_t contentHash() const;

  static int validSamples(int samplesPerSide);

  // The file (Terrain::path, resolved). Reading gives nothing, and says why in the log, when it is missing or bad.
  static std::optional<TerrainData> read(const std::string &file);
  bool write(const std::string &file) const;
  // A heightmap image (PNG, 8 or 16 bits) or raw 16-bit file (.r16, .raw: square, little-endian)
  bool importHeightmap(const std::string &file);

private:
  // The samples dig is to change, until `each` says to stop, and the area they are in. Whether there are any.
  bool digs(const glm::vec2 &center, float radius, bool hole, const std::function<bool(size_t)> &each,
            glm::ivec4 *area) const;
};

namespace terrain {
// The ground's height in the world at a place; nothing beyond its sides, nor in a hole. `origin` is the entity's
// position.
std::optional<float> heightAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z);
// The same, with every hole filled
std::optional<float> filledHeightAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z);
bool isHoleAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z);
glm::vec3 normalAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z);
// The layer there is the most of, 0 to 3; -1 beyond its sides
int layerAt(const Terrain &terrain, const glm::vec3 &origin, float x, float z);
struct Hit {
  glm::vec3 point, normal;
  float distance;
};
// Where a ray first goes into the ground from above; through its holes, unless they are to count as filled
std::optional<Hit> raycast(const Terrain &terrain, const glm::vec3 &origin, const glm::vec3 &from,
                           const glm::vec3 &direction, float maxDistance, bool filled = false);
} // namespace terrain
