#pragma once
// Draws the Grass components: each tuft of a cell is one instance of a bundle of blades that the vertex shader
// (grass.vert) makes from the tuft's number, lit at the blades' corners.
//
// Nothing about it changes from one frame to the next: with the distance the tufts thin out, the ones that go sinking
// into the ground while those that stay widen to cover for them; the last ones sink at the range; and a blade has fewer
// steps, its bend evened out before it loses them. The CPU only leaves out whole cells: out of the range, out of the
// view, or hidden behind the frame's occluders (OcclusionBuffer).

#include "foundation/ecs/componentManager.h"
#include "gpu/owned.h"
#include "rendering/shaderTypes.h"
#include <glm/glm.hpp>
#include <unordered_map>
#include <vector>

class OcclusionBuffer;
class Renderer;
struct Grass;
struct GrassCell;

class GrassRenderer {
public:
  static constexpr int kBlades = 12;     // of a tuft
  static constexpr int kMostPushers = 8; // of those that walk through a cell, how many bend it

  // The distances up to which a blade has 4 steps, and 2; from there on it has one
  static constexpr float kFourStepsTo = 5.0f, kTwoStepsTo = 16.0f;

  struct View {
    glm::vec3 eye{0.0f};
    const glm::vec4 *planes = nullptr;
    int planeCount = 0;
    float density = 1.0f; // the player's: how much of what was painted is drawn
    const OcclusionBuffer *occlusion = nullptr;
  };
  struct Stats {
    int cells = 0;    // drawn
    int occluded = 0; // left out, as hidden
    int tufts = 0;    // drawn
    int bent = 0;     // cells with somebody in them
    int uploaded = 0; // cells the GPU has
  };

  void draw(Renderer &renderer, ComponentManager &componentManager, const View &view, shaders::Draw draw);
  // A frame has none: what the GPU has of it goes after a while
  void rest();
  const Stats &stats() const { return m_stats; }
  void shutdown();

private:
  struct Uploaded {
    gpu::OwnedBuffer tufts;
    uint64_t used = 0; // the last frame it was in the range
  };
  struct Seen {
    float distance;
    const Grass *grass;
    float range;
    const GrassCell *cell;
    glm::ivec3 place;
    glm::vec3 origin; // of the entity
    uint64_t tufts;
  };
  void gather(ComponentManager &componentManager, const View &view);
  void findPushers(ComponentManager &componentManager, const View &view);
  uint64_t upload(const GrassCell &cell);

  // By GrassCell::edit, so that what an undo brings back is still there
  std::unordered_map<uint64_t, Uploaded> m_uploaded;
  std::vector<Seen> m_seen;
  std::vector<glm::vec4> m_pushers; // feet and radius
  gpu::OwnedBuffer m_indices[3];    // of a tuft, by how many steps a blade has
  uint64_t m_frame = 0;
  Stats m_stats;
};
