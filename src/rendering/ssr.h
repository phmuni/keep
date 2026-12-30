#pragma once
// Screen-space reflections (SSR): traces each glossy opaque pixel's reflection ray through the prepass depth buffer
// and reads the reflected radiance from the previous frame's resolved HDR color (reprojected by the camera's motion).
// Runs after the depth prepass and before the lit passes, so the lit shader can blend SSR into environmentLight().

#include "components/ssrSettings.h"
#include "gpu/owned.h"
#include "rendering/resources/shader.h"
#include <cstdint>
#include <glm/glm.hpp>

class Ssr {
public:
  struct Inputs {
    glm::ivec2 size{1};          // the render's
    gpu::Texture depth, surface; // the prepass', at the render size or at sizeFor's
    gpu::Texture previousColor;  // the last frame's HDR scene (or TAA's gathered picture)
    int camera = -1;
    int frame = 0; // TAA frame counter when TAA is on, 0 otherwise
    float nearPlane = 0.1f;
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};           // drawn projection (jittered when TAA is on)
    glm::mat4 unjitteredProjection{1.0f}; // unjittered projection for previous-frame reprojection
  };

  // How large the reflections of a render of this size are traced: the same, or half of it
  static glm::ivec2 sizeFor(glm::ivec2 renderSize, const SsrSettings &settings);
  // Traces SSR, through a depth of that size or of the render's
  void compute(const Inputs &inputs, const SsrSettings &settings);
  // Draws the SSR result alone (rgb * confidence) in the open pass.
  void drawDebug();
  // Drops temporal history so the next frame produces confidence 0 (probe fallback) before rebuilding.
  void invalidateHistory() { m_hasHistory = false; }
  bool hasHistory() const { return m_hasHistory; }
  // The reflections as traced, at sizeFor's size (RGBA16F: rgb radiance, a confidence), none before the first compute:
  // surface.frag brings them to the render size. And how far each of their pixels is, with its roughness.
  gpu::Texture texture() const { return m_traced; }
  gpu::Texture depths() const { return m_depths; }
  // For what traces its own (mirrors): the last frame's picture, none when it cannot be read, and the way there from
  // the camera's space. As of the last compute.
  gpu::Texture previousColor() const { return m_previousColor; }
  const glm::mat4 &viewToPreviousClip() const { return m_viewToPreviousClip; }
  // For a frame without reflections: frees what they take, and forgets the last ones
  void releaseReflections() {
    m_traced.reset();
    m_depths.reset();
    m_previousColor = {};
    m_hasHistory = false;
  }
  // Compiles its shaders ahead of the first compute
  void ensureShaders();
  void shutdown() { *this = Ssr(); }

private:
  bool m_hasHistory = false;
  int m_camera = -1;
  glm::mat4 m_prevViewProjection{1.0f};
  glm::mat4 m_viewToPreviousClip{1.0f};
  gpu::Texture m_previousColor;
  gpu::OwnedTexture m_traced; // RGBA16F, as traced
  gpu::OwnedTexture m_depths; // the view depth and roughness of each of its pixels
  Shader m_trace, m_debug;
};
