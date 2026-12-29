// The sizes the scene is drawn at, the shadow maps, counted drawing and the screen (see renderer.h).

#include "rendering/renderer.h"
#include "foundation/logger.h"
#include "rendering/resources/mesh.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// Shaders ask how much of the depth around a place is at or past it, and the GPU filters the answers
gpu::OwnedTexture makeShadowMaps(const char *name, gpu::TextureKind kind, int size, int layers) {
  gpu::TextureDesc desc;
  desc.name = name;
  desc.kind = kind;
  // A lamp's depths are those of a lens, whose steps grow with the distance: 16 bits of them show as stripes far away
  desc.format = kind == gpu::TextureKind::Array ? kSunShadowFormat : kLampShadowFormat;
  desc.width = desc.height = size;
  desc.layers = layers;
  desc.target = true;
  desc.sampling.compare = true;
  desc.sampling.wrap = kind == gpu::TextureKind::Array ? gpu::Wrap::Repeat : gpu::Wrap::Clamp;
  return gpu::createTexture(desc);
}

// 0, 2, 4 or 8: other numbers snap down (1 and below mean off)
int snapSamples(int samples) {
  if (samples >= 8)
    return 8;
  if (samples >= 4)
    return 4;
  return samples >= 2 ? 2 : 0;
}
} // namespace

void Renderer::init() {
  m_ready = true;
  m_screenSize = gpu::screenSize();
  m_postProcess.init();
  makeSunShadows();
  updateTargets();
}

void Renderer::makeSunShadows() {
  m_sunShadows = makeShadowMaps("sun shadows", gpu::TextureKind::Array, sunShadowMapSize(m_shadowQuality),
                                EngineConfig::SHADOW_CASCADES + 1); // one to spare, see renderFrameSun.cpp
  m_movingSunShadows.reset();                                       // made when something moves
  m_noMovingSunShadows = false;
  m_wideSunShadows = m_noWideSunShadows = false;
}

bool Renderer::reserveWideSunShadows() {
  if (m_wideSunShadows || m_noWideSunShadows)
    return m_wideSunShadows;
  constexpr int kHad = EngineConfig::SHADOW_CASCADES + 1;
  gpu::OwnedTexture maps = makeShadowMaps("sun shadows", gpu::TextureKind::Array, sunShadowMapSize(m_shadowQuality),
                                          kHad + EngineConfig::SHADOW_CASCADES);
  if (!maps) {
    LOG_W("[Renderer] No memory to keep the sun's shadows of a wide view while the camera zooms in");
    m_noWideSunShadows = true; // until the quality changes
    return false;
  }
  for (int layer = 0; layer < kHad; ++layer)
    gpu::copy(m_sunShadows, maps, gpu::Filter::Nearest, layer, 0, layer);
  m_sunShadows = std::move(maps);
  m_wideSunShadows = true;
  return true;
}

bool Renderer::reserveMovingSunShadows() {
  if (m_movingSunShadows || m_noMovingSunShadows)
    return static_cast<bool>(m_movingSunShadows);
  m_movingSunShadows = makeShadowMaps("moving sun shadows", gpu::TextureKind::Array, sunShadowMapSize(m_shadowQuality),
                                      EngineConfig::SHADOW_CASCADES);
  if (!m_movingSunShadows) {
    LOG_W("[Renderer] No memory to keep the sun's shadows while something moves: they are drawn again each frame");
    m_noMovingSunShadows = true; // until the quality changes
  }
  return static_cast<bool>(m_movingSunShadows);
}

void Renderer::setShadowQuality(ShadowQuality quality) {
  if (quality == m_shadowQuality)
    return;
  m_shadowQuality = quality;
  renewShadowMaps();
}

void Renderer::renewShadowMaps() {
  m_pointShadows.reset();
  m_movingPointShadows.reset();
  m_noMovingPointShadows = false; // made when a lamp casts
  m_maxPointShadows = EngineConfig::MAX_POINT_SHADOWS;
  if (m_ready)
    makeSunShadows();
}

void Renderer::shutdown() {
  m_ready = false;
  m_postProcess.shutdown();
  m_sunShadows.reset();
  m_movingSunShadows.reset();
  m_pointShadows.reset();
  m_movingPointShadows.reset();
  m_noMovingPointShadows = false;
}

void Renderer::beginFrame() {
  m_lastStats = std::exchange(m_stats, {});
  m_screenDrawn = false;
}

void Renderer::endScreenPass() {
  if (takeScreenPass())
    gpu::endPass();
}

void Renderer::endFrame() {
  endScreenPass();
  if (!m_screenDrawn) {
    gpu::beginPass({{screenTarget()}, {}, "nothing drawn"});
    gpu::endPass();
  }
  gpu::endFrame();
}

gpu::Target Renderer::screenTarget() {
  gpu::Target target{gpu::screen()};
  target.load = std::exchange(m_screenDrawn, true) ? gpu::Load::Keep : gpu::Load::Clear;
  target.clear = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  return target;
}

void Renderer::countDraw(int meshes, int triangles) {
  m_stats.drawCalls += 1;
  m_stats.meshesDrawn += meshes;
  m_stats.triangles += triangles;
}

void Renderer::drawMesh(const Mesh &mesh, uint32_t firstIndex, uint32_t indexCount, shaders::Draw draw, int instances,
                        bool edges) {
  draw.vertices = mesh.vertexAddress();
  draw.skins = mesh.skinAddress();
  draw.lightmapUvs = mesh.lightmapUvAddress();
  gpu::push(draw);
  const uint32_t perIndex = edges ? 2 : 1; // a triangle's three sides have two ends each
  gpu::bindIndices(edges ? mesh.edgeBuffer() : mesh.indexBuffer());
  gpu::drawIndexed(indexCount * perIndex, static_cast<uint32_t>(instances), firstIndex * perIndex);
  countDraw(instances, static_cast<int>(indexCount / 3) * instances);
}

void Renderer::beginSunShadow(int layer, bool moving, bool keep) {
  gpu::Target target{moving ? m_movingSunShadows : m_sunShadows, layer};
  target.load = keep ? gpu::Load::Keep : gpu::Load::Clear;
  target.clear.x = 1.0f;
  gpu::beginPass({{}, target, "sun shadow"});
}

bool Renderer::reservePointShadows(int lamps) {
  const int had = m_pointShadows ? m_pointShadowSlots : 0;
  if (lamps <= had || had >= m_maxPointShadows)
    return false;
  // Half of the most at first: few scenes have more of them in view, and each takes memory
  constexpr int kMost = EngineConfig::MAX_POINT_SHADOWS;
  const int slots = lamps <= kMost / 2 ? kMost / 2 : kMost;
  gpu::OwnedTexture maps =
      makeShadowMaps("point shadows", gpu::TextureKind::CubeArray, lampShadowSize(m_shadowQuality), slots);
  if (!maps) {
    LOG_W("[Renderer] No memory for the shadows of more than %d lamps", had);
    m_maxPointShadows = had; // the others light without them, until the quality changes
    return false;
  }
  m_pointShadows = std::move(maps);
  m_movingPointShadows.reset(); // there are to be as many of these
  m_noMovingPointShadows = false;
  m_pointShadowSlots = slots;
  return true;
}

bool Renderer::reserveMovingPointShadows() {
  if (m_movingPointShadows || m_noMovingPointShadows || !m_pointShadows)
    return static_cast<bool>(m_movingPointShadows);
  m_movingPointShadows = makeShadowMaps("moving point shadows", gpu::TextureKind::CubeArray,
                                        lampShadowSize(m_shadowQuality), m_pointShadowSlots);
  if (!m_movingPointShadows) {
    LOG_W("[Renderer] No memory to keep the lamps' shadows while something moves by: they are drawn again each frame");
    m_noMovingPointShadows = true;
  }
  return static_cast<bool>(m_movingPointShadows);
}

void Renderer::beginMovingPointShadow(int slot, int face) {
  const int layer = slot * 6 + face;
  gpu::copy(m_pointShadows, m_movingPointShadows, gpu::Filter::Nearest, layer, 0, layer);
  gpu::Target target{m_movingPointShadows, layer};
  target.load = gpu::Load::Keep;
  gpu::beginPass({{}, target, "moving point shadow"});
}

void Renderer::beginPointShadow(int slot, int face) {
  gpu::Target target{m_pointShadows, slot * 6 + face};
  target.clear.x = 1.0f;
  gpu::beginPass({{}, target, "point shadow"});
}

void Renderer::setMsaa(int samples) {
  m_antialiasing.msaa = snapSamples(samples);
  updateTargets();
}

void Renderer::setFsrSharpness(float stops) {
  m_antialiasing.fsrSharpness = std::isfinite(stops) ? std::clamp(stops, kMinFsrSharpness, kMaxFsrSharpness)
                                                     : AntialiasingSettings().fsrSharpness;
}

void Renderer::applyAntialiasing(PostProcess::Settings &settings) const {
  settings.fxaa = m_antialiasing.fxaa;
  settings.fsr = m_antialiasing.fsr;
  settings.fsrSharpness = m_antialiasing.fsrSharpness;
}

std::vector<uint8_t> Renderer::readScreen(int &width, int &height) {
  const gpu::Texture screen = gpu::screen();
  endScreenPass();
  if (!m_screenDrawn) {
    gpu::beginPass({{screenTarget()}, {}, "nothing drawn"});
    gpu::endPass();
  }
  std::vector<uint8_t> pixels = gpu::read(screen);
  width = gpu::descOf(screen).width;
  height = gpu::descOf(screen).height;
  // Its alpha is not meaningful (blending writes into it); screenshots are opaque
  for (size_t i = 3; i < pixels.size(); i += 4)
    pixels[i] = 255;
  return pixels;
}

bool Renderer::saveScreenshot(const std::string &path) {
  int width = 0, height = 0;
  std::vector<uint8_t> pixels = readScreen(width, height);
  if (pixels.empty()) {
    LOG_E("[Renderer] No memory to read the screen back for %s", path.c_str());
    return false;
  }
  SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, pixels.data(), width * 4);
  if (!surface) {
    LOG_E("[Renderer] Failed to create screenshot surface: %s", SDL_GetError());
    return false;
  }

  bool saved = SDL_SaveBMP(surface, path.c_str());
  SDL_DestroySurface(surface);
  if (!saved) {
    LOG_E("[Renderer] Failed to save screenshot to %s: %s", path.c_str(), SDL_GetError());
    return false;
  }

  LOG_I("[Renderer] Screenshot saved to %s", path.c_str());
  return true;
}

void Renderer::setScreenSize(glm::ivec2 size) {
  m_screenSize = glm::max(size, 1);
  if (m_view.active) { // the view stays inside the new size (the editor sets it again next frame)
    ViewRect keep = m_view;
    m_view = ViewRect();
    setViewRect(keep);
    return;
  }
  updateTargets();
}

void Renderer::setViewRect(const ViewRect &rect) {
  ViewRect wanted = rect;
  if (wanted.active) {
    // Inside the window, at least a pixel
    wanted.x = std::clamp(wanted.x, 0, m_screenSize.x - 1);
    wanted.y = std::clamp(wanted.y, 0, m_screenSize.y - 1);
    wanted.width = std::clamp(wanted.width, 1, m_screenSize.x - wanted.x);
    wanted.height = std::clamp(wanted.height, 1, m_screenSize.y - wanted.y);
  }
  if (wanted == m_view)
    return;
  m_view = wanted;
  updateTargets();
}

ViewRect Renderer::viewRect() const {
  return m_view.active ? m_view : ViewRect{0, 0, m_screenSize.x, m_screenSize.y, false};
}

void Renderer::setRenderScale(float scale) {
  // NaN would survive the clamp and size the targets with garbage
  m_renderScale = std::isnan(scale) ? 1.0f : std::clamp(scale, kMinRenderScale, kMaxRenderScale);
  m_drawScale = m_renderScale;
  updateTargets();
}

void Renderer::setDrawScale(float scale) {
  const float clamped = std::isnan(scale) ? m_renderScale : std::clamp(scale, kMinRenderScale, m_renderScale);
  if (clamped == m_drawScale)
    return;
  m_drawScale = clamped;
  updateTargets();
}

// The scene's targets follow the view's size times the draw scale; the screen is only drawn onto at the end
void Renderer::updateTargets() {
  if (!m_ready)
    return;
  // A target larger than the GPU allows would fail to be created: a 4K screen at 200 % is already 7680 pixels wide
  m_renderSize = glm::clamp(glm::ivec2(glm::round(glm::vec2(viewSize()) * m_drawScale)), 1,
                            std::max(gpu::limits().maxTextureSize, 1));
  m_postProcess.resize(m_renderSize, viewSize(), m_antialiasing.msaa);
  // The final pass fills the view, measured from the bottom
  m_postProcess.setOutputOrigin(m_view.active ? glm::ivec2(m_view.x, m_screenSize.y - m_view.y - m_view.height)
                                              : glm::ivec2(0));
  m_antialiasing.msaa = m_postProcess.samples(); // what the GPU gave
}
