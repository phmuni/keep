#pragma once
// Depth of field: what is not at the distance the camera is focused on is blurred, the more the farther from it
// (CameraFocus in components/camera.h).
//
// It runs on the HDR scene, so that a bright point becomes a bright disc, at half its size: every pixel gathers what
// is blurred around it. It comes before the temporal antialiasing, which then smooths its edges as all others, and
// before the particles and the trails, which are blurred by themselves (particle.vert, trailSystem.cpp). What is
// see-through has no depth in the scene: it is blurred as what is behind it, unless it hides more than half of that.

#include "components/camera.h"
#include "gpu/owned.h"
#include "rendering/resources/shader.h"
#include <glm/glm.hpp>

class DepthOfField {
public:
  // What the shaders take (lens.glsl), for a picture of that height: the distance in focus, and the radius in pixels
  // of what is infinitely far. No radius: all is sharp.
  static glm::vec2 lens(const CameraFocus &focus, int height);
  // The radius of what is that far away, whichever side of the focus it is on
  static float radius(glm::vec2 lens, float away);
  // Whether anything would look blurred
  static bool shows(const CameraFocus &focus, int height) { return lens(focus, height).y > 0.0f; }

  // The scene as that camera sees it (RGBA16F, of its size), until the next call. `projection`: what it was drawn with.
  // `seeThrough`: the depth of what is see-through and to be blurred by how far itself is, of the same size, or none.
  gpu::Texture draw(gpu::Texture scene, gpu::Texture depth, gpu::Texture seeThrough, const glm::mat4 &projection,
                    const CameraFocus &focus);
  static constexpr int kRestFrames = 300; // how long what is not used is kept: it may be back at any moment
  // In a frame without it: what it takes is let go once it has not been used for some seconds
  void rest();
  bool holdsTextures() const { return static_cast<bool>(m_result); }
  void ensureShaders(); // compiles them ahead of the first frame with it
  void shutdown() { *this = DepthOfField(); }

private:
  gpu::OwnedTexture m_half, m_gathered; // half the scene's size
  gpu::OwnedTexture m_tiles, m_around;  // a pixel for each 8x8 of those
  gpu::OwnedTexture m_result;
  int m_rested = 0; // frames
  Shader m_prepare, m_reach, m_gather, m_blend;
};
