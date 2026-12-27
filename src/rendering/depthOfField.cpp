// See depthOfField.h.

#include "rendering/depthOfField.h"

#include "rendering/fullscreen.h"
#include "rendering/shaderTypes.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kWidest = 0.02f;   // the largest radius of a blur, as a share of the picture's height
constexpr float kLeastSeen = 0.5f; // pixels

gpu::OwnedTexture makeWritten(const char *name, gpu::Format format, glm::ivec2 size) {
  gpu::TextureDesc desc;
  desc.name = name;
  desc.format = format;
  desc.width = size.x;
  desc.height = size.y;
  desc.storage = true;
  desc.sampling.filter = gpu::Filter::Linear;
  desc.sampling.wrap = gpu::Wrap::Clamp;
  return gpu::createTexture(desc);
}
} // namespace

glm::vec2 DepthOfField::lens(const CameraFocus &focus, int height) {
  const CameraFocus within = focus.clamped();
  const float radius = within.blur * kWidest * static_cast<float>(height);
  return {within.distance, radius > kLeastSeen ? radius : 0.0f};
}

float DepthOfField::radius(glm::vec2 lens, float away) { // as lens.glsl
  return away > 0.0f ? lens.y * std::min(std::abs(away - lens.x) / away, 1.0f) : 0.0f;
}

void DepthOfField::ensureShaders() {
  if (m_blend.isValid())
    return;
  m_prepare = Shader("dofPrepare.comp");
  m_reach = Shader("dofReach.comp");
  m_gather = Shader("dofGather.comp");
  m_prepare.prepareCompute();
  m_reach.prepareCompute();
  m_gather.prepareCompute();
  m_blend = fullscreenShader("dofBlend.frag", {gpu::Format::RGBA16F});
}

gpu::Texture DepthOfField::draw(gpu::Texture scene, gpu::Texture depth, gpu::Texture seeThrough,
                                const glm::mat4 &projection, const CameraFocus &focus) {
  ensureShaders();
  m_rested = 0;
  const glm::ivec2 size = sizeOf(scene), half = (size + 1) / 2, tiles = (half + 7) / 8;
  if (!m_result || sizeOf(m_result) != size) {
    m_result = makeTarget("depth of field", gpu::Format::RGBA16F, size, gpu::Filter::Linear);
    m_half = makeWritten("depth of field, half", gpu::Format::RGBA16F, half);
    m_gathered = makeWritten("depth of field, gathered", gpu::Format::RGBA16F, half);
    m_tiles = makeWritten("depth of field, tiles", gpu::Format::RG16F, tiles);
    m_around = makeWritten("depth of field, tiles around", gpu::Format::RG16F, tiles);
  }
  const glm::vec2 lens = DepthOfField::lens(focus, size.y);
  const glm::vec2 depthInfo(projection[2][2], projection[3][2]);
  const glm::uvec3 groups(tiles, 1);

  shaders::DofPreparePush prepare;
  prepare.scene = scene;
  prepare.depth = depth;
  prepare.seeThrough = seeThrough;
  prepare.target = m_half;
  prepare.tiles = m_tiles;
  prepare.depthInfo = depthInfo;
  prepare.lens = {lens.x, lens.y * 0.5f};
  m_prepare.dispatch(prepare, groups, {m_half, m_tiles});

  shaders::DofGatherPush gather;
  gather.source = m_half;
  gather.target = m_gathered;
  gather.pixel = 1.0f / glm::vec2(half);
  gather.around = m_around;
  gather.reach = std::max(lens.y * 0.5f, 1.0f);

  shaders::DofReachPush reach;
  reach.tiles = m_tiles;
  reach.target = m_around;
  reach.around = static_cast<int>(std::ceil((gather.reach + 1.0f) / 8.0f));
  m_reach.dispatch(reach, glm::uvec3((tiles + 7) / 8, 1), {m_around});
  m_gather.dispatch(gather, groups, {m_gathered});

  shaders::DofBlendPush blend;
  blend.scene = scene;
  blend.depth = depth;
  blend.seeThrough = seeThrough;
  blend.blurred = m_gathered;
  blend.depthInfo = depthInfo;
  blend.lens = lens;
  blend.spread = gather.pixel * glm::clamp(gather.reach / 10.0f, 0.4f, 1.5f);
  fullscreenPass("depth of field", m_result, m_blend, blend);
  return m_result;
}

void DepthOfField::rest() {
  if (!m_result || ++m_rested < kRestFrames)
    return;
  m_half.reset();
  m_tiles.reset();
  m_around.reset();
  m_gathered.reset();
  m_result.reset();
}
