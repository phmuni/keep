// HDR target (multisampled when MSAA is on), bloom mip chain, FXAA and FSR passes and the final composite pass.

#include "rendering/postProcess.h"

#include "foundation/profiler.h"
#include "rendering/fullscreen.h"
#include "rendering/shaderTypes.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// Bloom levels from half size down. 5 spread a highlight widely; a 6th would be a few dozen texels across, and its
// blocky shape shows as a rectangle around bright objects.
constexpr int kBloomLevels = 5;
constexpr gpu::Format kSceneFormat = gpu::Format::RGBA16F;

// 0 (off) or a count the GPU has
int effectiveSamples(int requested) {
  const int samples = requested < 2 ? 1 : gpu::samplesFor(requested);
  return samples < 2 ? 0 : samples;
}

void ensureTarget(gpu::OwnedTexture &target, const char *name, gpu::Format format, glm::ivec2 size,
                  gpu::Filter filter = gpu::Filter::Linear) {
  if (!target || sizeOf(target) != size)
    target = makeTarget(name, format, size, filter);
}

gpu::OwnedTexture makeMetered() {
  gpu::TextureDesc desc;
  desc.name = "exposure";
  desc.format = gpu::Format::R32F; // (half floats are too coarse for the small steps it takes)
  desc.width = 2;
  desc.storage = true;
  desc.sampling.filter = desc.sampling.mipmaps = gpu::Filter::Nearest;
  desc.sampling.wrap = gpu::Wrap::Clamp;
  return gpu::createTexture(desc);
}

// Untouched, the shaders that know no grading are used: the picture is the same to the last bit
bool grades(const PostProcess::Settings &shown) {
  ColorGrading settings = shown.grading;
  if (settings.vignette <= 0.0f)
    settings.vignetteColor = ColorGrading().vignetteColor; // of nothing
  return shown.brightness != 1.0f || !(settings == ColorGrading());
}

shaders::Grading gradingOf(const PostProcess::Settings &shown) {
  const ColorGrading &settings = shown.grading;
  shaders::Grading grading;
  grading.saturation = settings.saturation;
  grading.contrast = settings.contrast;
  // As much light as before, in other colors
  const float warm = settings.temperature * 0.3f, magenta = settings.tint * 0.3f;
  const glm::vec3 balance(1.0f + warm + magenta * 0.5f, 1.0f - magenta, 1.0f - warm + magenta * 0.5f);
  grading.balance = balance / glm::dot(balance, glm::vec3(0.2126f, 0.7152f, 0.0722f));
  grading.shadows = settings.shadows;
  grading.midtones = settings.midtones;
  grading.highlights = settings.highlights;
  grading.vignette = settings.vignette;
  grading.vignetteColor = settings.vignetteColor;
  grading.gamma = 1.0f / shown.brightness;
  return grading;
}

gpu::OwnedTexture makeBloomLevel(glm::ivec2 size) {
  gpu::TextureDesc desc;
  desc.name = "bloom";
  // Half the memory of the other, which every GPU can write to
  desc.format = gpu::isWritable(gpu::Format::RG11B10F) ? gpu::Format::RG11B10F : gpu::Format::RGBA16F;
  desc.width = size.x;
  desc.height = size.y;
  desc.storage = true;
  desc.sampling.filter = gpu::Filter::Linear;
  desc.sampling.wrap = gpu::Wrap::Clamp;
  return gpu::createTexture(desc);
}
} // namespace

void PostProcess::init() {
  m_tonemap = fullscreenShader("tonemap.frag", {gpu::Format::Screen}); // straightToScreen
  gpu::PipelineDesc display;
  display.colors[0] = gpu::Format::RGBA8;
  m_tonemap.prepare(display);
  display.depth = gpu::Format::Depth; // with particles over it
  m_tonemap.prepare(display);
  m_composite = fullscreenShader("composite.frag", {gpu::Format::Screen});
  // Ready before they are first needed, which is in the middle of a game, as one comes near an area
  m_gradedTonemap = fullscreenShader("tonemap.frag", {gpu::Format::Screen}, gpu::Blend::None, "#define GRADED\n");
  m_gradedComposite = fullscreenShader("composite.frag", {gpu::Format::Screen}, gpu::Blend::None, "#define GRADED\n");
  m_exposure = Shader("exposure.comp");
  m_exposure.prepareCompute();
  m_bloomDownsample = Shader("bloomDownsample.comp");
  m_bloomUpsample = Shader("bloomUpsample.comp");
  m_bloomDownsample.prepareCompute();
  m_bloomUpsample.prepareCompute();
}

void PostProcess::shutdown() { *this = PostProcess(); }

void PostProcess::resize(glm::ivec2 size, glm::ivec2 displaySize, int samples) {
  size = glm::max(size, 1);
  m_displaySize = glm::max(displaySize, 1);
  samples = effectiveSamples(samples);
  if (size == m_size && samples == m_samples && m_sceneColor)
    return;
  m_size = size;
  m_samples = samples;
  m_shown = {};
  if (!m_beforeResize) // else what is there now was not drawn into since
    m_beforeResize = std::move(m_sceneColor);
  m_use = {};
  m_previousDepth.reset();
  m_samplesColor.reset();
  m_samplesDepth.reset();
  m_sceneSoFar.reset();
  m_over.reset();
  // 16-bit float color (alpha too, for blending) and depth. With MSAA these are what the samples resolve into.
  m_sceneColor = makeTarget("scene", kSceneFormat, size, gpu::Filter::Linear);
  m_sceneDepth = makeTarget("scene depth", gpu::Format::Depth, size);
  if (samples) {
    m_samplesColor = makeTarget("scene samples", kSceneFormat, size, gpu::Filter::Nearest, samples);
    m_samplesDepth = makeTarget("scene depth samples", gpu::Format::Depth, size, gpu::Filter::Nearest, samples);
  }
}

gpu::PipelineDesc PostProcess::sceneFormats() const {
  gpu::PipelineDesc desc;
  desc.colors[0] = kSceneFormat;
  desc.depth = gpu::Format::Depth;
  desc.samples = std::max(m_samples, 1);
  return desc;
}

void PostProcess::beginScenePass(gpu::Load load, const glm::vec3 &clearColor, bool last) {
  gpu::Target color, depth;
  color.load = depth.load = load;
  color.clear = glm::vec4(clearColor, 1.0f);
  depth.clear = glm::vec4(1.0f);
  if (m_samples) {
    color.texture = m_samplesColor;
    color.resolve = m_sceneColor;
    depth.texture = m_samplesDepth;
    color.store = depth.store = !last;
    if (last && m_use.readsDepth)
      depth.resolve = m_sceneDepth;
  } else {
    color.texture = m_sceneColor;
    depth.texture = m_sceneDepth;
    depth.store = !last || m_use.readsDepth;
  }
  gpu::beginPass({{color}, depth, "scene"});
}

void PostProcess::beginScene(const glm::vec3 &clearColor, const SceneUse &use) {
  if (use.readsPreviousColor && !m_beforeResize && !m_shown) { // drawn into another, then
    std::swap(m_sceneColor, m_sceneSoFar);
    if (!m_sceneColor)
      m_sceneColor = makeTarget("scene", kSceneFormat, m_size, gpu::Filter::Linear);
  }
  m_shown = {};
  if (use.keepsPreviousDepth) {
    const bool known = m_use.readsDepth;
    std::swap(m_sceneDepth, m_previousDepth);
    if (!m_sceneDepth)
      m_sceneDepth = makeTarget("scene depth", gpu::Format::Depth, m_size);
    if (!known)
      m_previousDepth.reset();
  } else {
    m_previousDepth.reset();
  }
  m_use = use;
  if (!use.interrupted && !use.readsPreviousColor)
    m_sceneSoFar.reset();
  beginScenePass(gpu::Load::Clear, clearColor, !use.interrupted);
}

gpu::Texture PostProcess::interruptScene() {
  gpu::endPass();
  if (!m_sceneSoFar)
    m_sceneSoFar = makeTarget("scene so far", kSceneFormat, m_size, gpu::Filter::Linear);
  if (m_samples) { // the samples go on, and are resolved into the other of the two: nothing to copy
    std::swap(m_sceneColor, m_sceneSoFar);
  } else {
    PROFILE_GPU("opaque copy");
    gpu::copy(m_sceneColor, m_sceneSoFar);
  }
  return m_sceneSoFar;
}

void PostProcess::resumeScene() { beginScenePass(gpu::Load::Keep, {}, true); }

void PostProcess::endScene() {
  gpu::endPass();
  m_beforeResize.reset();
}

glm::ivec2 PostProcess::shownSize() const { return m_shown ? sizeOf(m_shown) : m_size; }

glm::ivec2 PostProcess::displayTargetSize() const { return shownSize(); }

bool PostProcess::fsrUpscales(const Settings &settings) const {
  return settings.fsr && glm::any(glm::lessThan(shownSize(), m_displaySize));
}

// Whether the display target can be left out, the tone mapped scene going to the screen in the pass that adds the bloom
bool PostProcess::straightToScreen(const Settings &settings) const {
  return !settings.drawnOver && !settings.fxaa && shownSize() == m_displaySize;
}

void PostProcess::restartExposure() { m_exposureStarts = kExposureStarts; }

void PostProcess::expose(const Settings &settings) {
  const Exposure &exposure = settings.exposure.settings;
  m_fixedExposure = std::exp2(exposure.compensation);
  const bool starts = m_exposureStarts > 0;
  if (starts)
    --m_exposureStarts;
  if (!(settings.exposure.automatic > 0.0f)) {
    m_metered.reset(); // once it is automatic again it starts from what was shown: no stops of its own
    m_meteredBefore.reset();
    return;
  }
  PROFILE_GPU("exposure");
  std::swap(m_metered, m_meteredBefore);
  if (!m_metered)
    m_metered = makeMetered();
  const auto share = [&](float perSecond) { return 1.0f - std::exp(-perSecond * std::max(settings.seconds, 0.0f)); };
  shaders::ExposurePush push;
  push.scene = sceneColor();
  push.before = m_meteredBefore; // none in the first frame
  push.starts = starts;
  push.target = m_metered;
  push.minimum = exposure.minimum;
  push.maximum = exposure.maximum;
  push.compensation = exposure.compensation;
  push.automatic = settings.exposure.automatic;
  push.toBright = share(exposure.toBright);
  push.toDark = share(exposure.toDark);
  push.gammaCorrect = settings.gammaCorrect;
  m_exposure.dispatch(push, glm::uvec3(1), {m_metered});
}

void PostProcess::drawTonemap(const Settings &settings, gpu::Texture bloom) const {
  shaders::TonemapPush push;
  push.scene = sceneColor();
  push.bloom = bloom;
  push.bloomStrength = settings.bloomStrength;
  push.sharpening = fsrUpscales(settings) ? 0.0f : settings.sharpening;
  push.gammaCorrect = settings.gammaCorrect;
  push.metered = m_metered;
  push.fixedExposure = m_fixedExposure;
  const bool graded = straightToScreen(settings) && grades(settings);
  if (graded)
    push.grading = gradingOf(settings);
  drawFullscreen(graded ? m_gradedTonemap : m_tonemap, push);
}

bool PostProcess::beginDisplay(const Settings &settings) {
  if (straightToScreen(settings))
    return false;
  const glm::ivec2 size = shownSize();
  // Linear, since the final pass stretches it onto the screen when the render scale is not 1 (at 1 every sample lands
  // on a texel's center, so the image is untouched)
  ensureTarget(m_display, "display", gpu::Format::RGBA8, size);
  gpu::Target color{m_display}, depth;
  color.load = gpu::Load::Discard;
  if (settings.drawnOver) {
    if (size == m_size) {
      depth.texture = m_sceneDepth;
    } else {
      ensureTarget(m_displayDepth, "display depth", gpu::Format::Depth, size, gpu::Filter::Nearest);
      if (!m_depthCopy.isValid())
        m_depthCopy = Shader("fullscreen.vert", "depthCopy.frag");
      gpu::beginPass({{}, {m_displayDepth}, "display depth"});
      gpu::setDepth(gpu::Compare::Always, true);
      drawFullscreen(m_depthCopy, shaders::TexturePush{m_sceneDepth});
      gpu::endPass();
      depth.texture = m_displayDepth;
    }
    depth.load = gpu::Load::Keep;
  }
  gpu::beginPass({{color}, depth, "display"});
  if (depth.texture)
    gpu::setDepth(gpu::Compare::Always, false);
  drawTonemap(settings, {});
  if (depth.texture)
    gpu::setDepth(gpu::Compare::LessEqual, false);
  return true;
}

void PostProcess::endDisplay() { gpu::endPass(); }

void PostProcess::beginOverScene(bool verticesRead) {
  if (m_shown && !m_mayDrawOver) {
    ensureTarget(m_over, "scene and particles", kSceneFormat, sizeOf(m_shown));
    gpu::copy(m_shown, m_over);
    m_shown = m_over;
  }
  gpu::Target color{sceneColor()};
  color.load = gpu::Load::Keep;
  gpu::beginPass({{color}, {}, "over the scene", verticesRead});
}

void PostProcess::beginOverDisplay(bool withDepth) {
  gpu::Target color{m_display}, depth;
  color.load = gpu::Load::Keep;
  if (withDepth) {
    depth.texture = shownSize() == m_size ? m_sceneDepth : m_displayDepth;
    depth.load = gpu::Load::Keep;
  }
  gpu::beginPass({{color}, depth, "over the display"});
  if (withDepth)
    gpu::setDepth(gpu::Compare::LessEqual, false);
}

// The scene's highlights, spread: half its size. None when it is off or the scene is too small for any.
gpu::Texture PostProcess::drawBloom(const Settings &settings) {
  if (!settings.bloom)
    return {};
  glm::ivec2 size = shownSize();
  if (m_bloomDown.empty() || sizeOf(m_bloomDown[0]) != glm::max(size / 2, 1)) {
    m_bloomDown.clear();
    m_bloomUp.clear();
    for (int i = 0; i < kBloomLevels && size.x > 2 && size.y > 2; ++i) {
      size = glm::max(size / 2, 1);
      if (i > 0)
        m_bloomUp.push_back(makeBloomLevel(sizeOf(m_bloomDown.back())));
      m_bloomDown.push_back(makeBloomLevel(size));
    }
  }
  if (m_bloomDown.empty())
    return {};
  PROFILE_GPU("bloom");

  // One of `target` for each of its pixels, in groups of 8 by 8
  const auto step = [](const Shader &shader, auto push, gpu::Texture target) {
    push.target = target;
    push.texel = 1.0f / glm::vec2(sizeOf(push.source));
    push.pixel = 1.0f / glm::vec2(sizeOf(target));
    shader.dispatch(push, glm::uvec3((sizeOf(target) + 7) / 8, 1), {target});
  };
  // Down: scene -> half -> quarter..., the first step keeping only highlights
  shaders::BloomDownsamplePush down;
  down.threshold = settings.bloomThreshold;
  down.knee = settings.bloomThreshold * 0.25f;
  down.source = sceneColor();
  down.prefilter = 1;
  down.metered = m_metered;
  down.fixedExposure = m_fixedExposure;
  down.gammaCorrect = settings.gammaCorrect;
  for (const gpu::OwnedTexture &level : m_bloomDown) {
    step(m_bloomDownsample, down, level);
    down.source = level;
    down.prefilter = 0;
  }
  // Up: each level added to the next larger one, ending in the half-size level
  gpu::Texture shown = m_bloomDown.back();
  for (size_t i = m_bloomUp.size(); i > 0; --i) {
    shaders::BloomUpsamplePush up;
    up.source = shown;
    up.larger = m_bloomDown[i - 1];
    shown = m_bloomUp[i - 1];
    step(m_bloomUpsample, up, shown);
  }
  return shown;
}

void PostProcess::finish(const Settings &settings, const gpu::Target &screen, bool staysOpen) {
  const gpu::Texture bloom = drawBloom(settings);
  const bool straight = straightToScreen(settings);

  // The display image through the filters. FXAA first, at the display target's size, so the upscale gets a clean image.
  gpu::Texture image = m_display;
  if (settings.fxaa) {
    PROFILE_GPU("fxaa");
    if (!m_fxaaShader.isValid())
      m_fxaaShader = fullscreenShader("fxaa.frag", {gpu::Format::RGBA8});
    ensureTarget(m_fxaa, "fxaa", gpu::Format::RGBA8, sizeOf(image));
    fullscreenPass("fxaa", m_fxaa, m_fxaaShader, shaders::FxaaPush{image, 1.0f / glm::vec2(sizeOf(image))});
    image = m_fxaa;
  }
  // FSR 1: EASU upscales render size -> screen size, RCAS sharpens. Only while the render size is below the screen's;
  // at 1 or above there is nothing to reconstruct, so the image goes straight on (above 1 it is a plain downsample).
  if (fsrUpscales(settings)) {
    PROFILE_GPU("fsr");
    if (!m_easu.isValid()) {
      m_easu = fullscreenShader("fsrEasu.frag", {gpu::Format::RGBA8});
      m_rcas = fullscreenShader("fsrRcas.frag", {gpu::Format::RGBA8});
    }
    ensureTarget(m_upscaled, "upscaled", gpu::Format::RGBA8, m_displaySize);
    ensureTarget(m_sharpened, "sharpened", gpu::Format::RGBA8, m_displaySize);
    fullscreenPass("fsr easu", m_upscaled, m_easu, shaders::FsrEasuPush{image, sizeOf(image), m_displaySize});
    fullscreenPass("fsr rcas", m_sharpened, m_rcas,
                   shaders::FsrRcasPush{m_upscaled, std::clamp(settings.fsrSharpness, 0.0f, 2.0f)});
    image = m_sharpened;
  }

  // Onto the screen, at its own size: this is where the render scale is undone (by the stretch, if FSR did not)
  PROFILE_GPU("composite");
  gpu::beginPass({{screen}, {}, "composite"});
  gpu::setViewport(m_outputOrigin.x, m_outputOrigin.y, m_displaySize.x, m_displaySize.y);
  gpu::setScissor(m_outputOrigin.x, m_outputOrigin.y, m_displaySize.x, m_displaySize.y);
  if (straight)
    drawTonemap(settings, bloom);
  else
    drawFullscreen(grades(settings) ? m_gradedComposite : m_composite,
                   shaders::CompositePush{image, bloom, settings.bloomStrength, settings.gammaCorrect ? 1 : 0,
                                          gradingOf(settings)});
  if (!staysOpen)
    gpu::endPass();
}
