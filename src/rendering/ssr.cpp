// Screen-space reflections pass (see ssr.h).

#include "rendering/ssr.h"
#include "foundation/profiler.h"
#include "rendering/fullscreen.h"
#include "rendering/shaderTypes.h"
#include <algorithm>

void Ssr::ensureShaders() {
  if (m_trace.isValid())
    return;
  m_trace = fullscreenShader("ssr.frag", {gpu::Format::RGBA16F, gpu::Format::RG16F});
}

glm::ivec2 Ssr::sizeFor(glm::ivec2 renderSize, const SsrSettings &settings) {
  return glm::max(renderSize / (settings.halfResolution ? 2 : 1), 1);
}

void Ssr::compute(const Inputs &inputs, const SsrSettings &requested) {
  if (!inputs.depth || !inputs.surface)
    return;
  ensureShaders();
  const SsrSettings settings = requested.clamped();
  // The last frame's picture may be of another size (dynamic resolution): it is read by where on the screen
  const bool historyValid = m_hasHistory && inputs.previousColor && inputs.camera == m_camera;
  const glm::ivec2 size = sizeFor(inputs.size, settings);
  if (!m_traced || sizeOf(m_traced) != size) {
    m_traced = makeTarget("reflections traced", gpu::Format::RGBA16F, size);
    m_depths = makeTarget("reflections' depth", gpu::Format::RG16F, size);
  }

  // Computed in doubles so camera motion far from the world origin stays accurate
  m_previousColor = historyValid ? inputs.previousColor : gpu::Texture();
  if (historyValid)
    m_viewToPreviousClip = glm::mat4(glm::dmat4(m_prevViewProjection) * glm::inverse(glm::dmat4(inputs.view)));
  {
    PROFILE_GPU("ssr");
    shaders::SsrData data;
    data.projection = inputs.projection;
    data.viewToPreviousClip = m_viewToPreviousClip;
    data.previous = m_previousColor;
    data.depth = inputs.depth;
    data.surface = inputs.surface;
    data.depthScale = sizeOf(inputs.depth).x > size.x ? 2 : 1; // pixels of the depth to one of the reflections
    data.steps = ssrStepCount(settings.quality);
    data.reach = settings.maxDistance;
    data.thickness = settings.thickness;
    data.roughest = settings.maxRoughness;
    data.intensity = settings.intensity;
    data.near = std::max(inputs.nearPlane, 0.01f);
    data.frame = inputs.frame;
    gpu::Target color{m_traced}, depth{m_depths};
    color.load = depth.load = gpu::Load::Discard;
    gpu::beginPass({{color, depth}, {}, "ssr"});
    drawFullscreen(m_trace, gpu::allocateValue(data));
    gpu::endPass();
  }
  m_prevViewProjection = inputs.unjitteredProjection * inputs.view;
  m_camera = inputs.camera;
  m_hasHistory = true;
}

void Ssr::drawDebug() {
  if (!m_traced)
    return;
  if (!m_debug.isValid())
    m_debug = fullscreenShader("ssrDebug.frag", {gpu::Format::Screen});
  drawFullscreen(m_debug, shaders::TexturePush{m_traced});
}
