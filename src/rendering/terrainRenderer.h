#pragma once
// Draws Terrains (see components/terrain.h): squares of one small grid, small and close together near the camera, wide
// far away, whose corners the vertex shader (terrain.vert) lifts to the heights in a texture. A
// corner slides to the place it has in the coarser grid as it gets farther, so the detail changes without popping and
// squares of different sizes meet without gaps. Its holes are cut out pixel by pixel, whatever the detail, by a shader
// of its own (HOLES) for the squares that have some. Main thread only.

#include "foundation/ecs/componentManager.h"
#include "gpu/owned.h"
#include "rendering/shaderTypes.h"
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

class Renderer;
struct Terrain;

class TerrainRenderer {
public:
  // What a pass sees: the detail is for `eye`, which every pass of a frame shares, so shadows fit what is drawn
  struct View {
    glm::vec3 eye{0.0f};
    const glm::vec4 *planes = nullptr; // around what is seen
    int planeCount = 0;
    float detail = 1.0f; // 1 over the LOD bias: higher is finer
    bool edges = false;  // the sides of the triangles, for a shader used with gpu::Topology::Lines
  };

  // Brings the textures up to the components (creating, updating, letting go). Before the frame's passes.
  void update(ComponentManager &componentManager);
  bool empty() const { return m_terrains.empty(); }
  // Draws every terrain in the open pass. `use` puts a shader in use (terrain.vert), for squares with holes or for
  // whole ones; whether it could. `draw` has all but `extra`.
  using UseShader = std::function<bool(bool holes)>;
  void draw(Renderer &renderer, ComponentManager &componentManager, const View &view, shaders::Draw draw,
            const UseShader &use);
  // A number that changes when what casts a shadow within a sphere does (0: nothing there)
  uint64_t shadowHash(ComponentManager &componentManager, const glm::vec3 &center, float radius) const;
  int squaresDrawn() const { return m_squares; }       // by the last draw
  int cutSquaresDrawn() const { return m_cutSquares; } // those of them that have holes

  void shutdown();

private:
  static constexpr int kGrid = shaders::kTerrainGrid; // quads along a square's side
  static constexpr int kLayerSize = 1024;             // texels along a layer's

  struct Ground {
    uint64_t edit = 0;
    int samples = 0;
    gpu::OwnedTexture heights, weights, colors, normals;
    gpu::OwnedTexture holes; // 1 at the samples of TerrainData::holes; none without any
    std::string layerKey;    // the images in colors and normals
    // The lowest and highest sample of each square, by level: level 0 has kGrid quads to a side, the last is one square
    std::vector<std::vector<glm::u16vec2>> bounds;
    // Likewise, how much of each square is missing
    enum class Cut : uint8_t { None, Some, All };
    std::vector<std::vector<Cut>> cuts;
    bool seen = false;
  };
  std::unordered_map<Entity, Ground> m_terrains;
  // Of the grid, and of its triangles' sides. The vertex shader places the corners by their number.
  gpu::OwnedBuffer m_indices, m_edges;
  int m_squares = 0, m_cutSquares = 0;

  static void uploadData(Ground &ground, const Terrain &terrain);
  static void uploadLayers(Ground &ground, const Terrain &terrain);
};
