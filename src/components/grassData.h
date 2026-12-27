#pragma once
// The tufts of a Grass, in cells, and their file. No GPU; any thread that has it alone.

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A tuft as the file and the shaders have it (Tuft of grass.glsl)
struct GrassTuft {
  uint16_t x, y, z; // its place in the cell, 0 to 65535 each way
  uint16_t height;  // 65535: GrassData::kTallest
  uint8_t red, green, blue;
  uint8_t spread;           // how far its blades stand from its middle; 255: GrassData::kWidest
  uint8_t normalX, normalZ; // of the ground, -1 to 1
  uint16_t seed; // what its blades are like. The tufts of a cell go by it, so the first of them are a thinner
                 // field of the same grass.
};
static_assert(sizeof(GrassTuft) == 16);

// A cube of the world and what grows in it. Never changed once it is in a GrassData: a change makes another.
struct GrassCell {
  std::vector<GrassTuft> tufts;
  glm::vec3 low{0.0f}, high{0.0f}; // around the blades, in the entity's own space
  uint64_t edit = 0;               // each one's own
};

struct GrassData {
  static constexpr float kCell = 8.0f, kTallest = 3.0f, kWidest = 1.0f;
  static constexpr size_t kMostInCell = 8192;

  // A tuft in the entity's own space
  struct Plant {
    glm::vec3 at{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 color{0.3f, 0.43f, 0.17f};
    float height = 0.4f;
    float spread = 0.15f;
    uint16_t seed = 0;
  };
  enum class Change { None, Changed, Removed };
  struct ByPlace { // by x, then z, then y: those in a range of x are together
    bool operator()(const glm::ivec3 &a, const glm::ivec3 &b) const {
      return a.x != b.x ? a.x < b.x : a.z != b.z ? a.z < b.z : a.y < b.y;
    }
  };
  using Cells = std::map<glm::ivec3, std::shared_ptr<const GrassCell>, ByPlace>;

  GrassData();

  // What each of the tufts in a box is, and may be made: `change` alters the Plant and says so
  void change(const glm::vec3 &low, const glm::vec3 &high, const std::function<Change(Plant &)> &change);
  void visit(const glm::vec3 &low, const glm::vec3 &high, const std::function<void(const Plant &)> &visit) const;
  // Those with a place or a size that is no number are left out, and so is what a cell has no room for
  void add(const std::vector<Plant> &plants);

  const Cells &cells() const { return m_cells; }
  size_t count() const { return m_count; }
  // A number of its own for each change, so that whoever holds a copy (a file) knows that it is old
  uint64_t edit = 0;

  // The file (Grass::path, resolved). Reading gives nothing, and says why in the log, when it is missing or bad.
  static std::optional<GrassData> read(const std::string &file);
  bool write(const std::string &file) const;

private:
  void put(const glm::ivec3 &place, std::vector<GrassTuft> tufts); // an empty one goes
  void touch();

  Cells m_cells;
  size_t m_count = 0;
};
