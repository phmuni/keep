#pragma once
// Antialiasing and upscaling settings (GameGraphics::setMsaa, setFxaa, setTaa, setFsr, setFsrSharpness; project.json's
// "graphics"). Plain data: the renderer applies it (Renderer::setMsaa and friends) and the engine, the pause menu and
// the editor pass it around.

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

// Dynamic resolution (GameGraphics::setDynamicResolution, dynamicResolution.h): while on, the render scale drops below
// the one chosen, down to minScale, when the GPU cannot keep up with targetFps. Off by default.
struct DynamicResolutionSettings {
  bool enabled = false;
  float targetFps = 60.0f; // 20 to 240
  float minScale = 0.6f;   // 0.5 to 1: the lowest render scale it may use

  DynamicResolutionSettings clamped() const {
    DynamicResolutionSettings result = *this;
    result.targetFps = std::isfinite(targetFps) ? std::clamp(targetFps, 20.0f, 240.0f) : 60.0f;
    result.minScale = std::isfinite(minScale) ? std::clamp(minScale, 0.5f, 1.0f) : 0.6f;
    return result;
  }
  // With the player's frame limit (0: none): sharpness given up for frames the limit never shows would be for nothing
  DynamicResolutionSettings within(int frameLimit) const {
    DynamicResolutionSettings result = *this;
    if (frameLimit > 0)
      result.targetFps = std::min(targetFps, static_cast<float>(frameLimit));
    return result;
  }
};

// How detailed shadows are (GameGraphics::setShadowQuality): the texels on a side of the maps they are drawn into. High
// takes 384 MB of video memory with up to eight lamps casting and 576 MB with more, Medium a quarter of that, Low a
// sixteenth.
enum class ShadowQuality { Low, Medium, High };
const char *shadowQualityName(ShadowQuality quality); // "low", "medium", "high"
std::optional<ShadowQuality> shadowQualityFromName(std::string_view name);
// How a far model and its impostor change places (GameGraphics::setImpostorFade). Dither: each pixel shows one of the
// two, more and more of them the new one. Alpha: one blends over the other, which is drawn whole meanwhile. None: from
// one frame to the next.
enum class ImpostorFade { Dither, Alpha, None };
const char *impostorFadeName(ImpostorFade fade); // "dither", "alpha", "none"
std::optional<ImpostorFade> impostorFadeFromName(std::string_view name);

// Of each of the sun's cascades, and of a face of a lamp's cube
constexpr int sunShadowSize(ShadowQuality quality) {
  return quality == ShadowQuality::Low ? 1024 : quality == ShadowQuality::High ? 4096 : 2048;
}
// The texture of one of those: a border of an eighth more, for the camera to move over (systems/render/shadowTiles.h)
constexpr int sunShadowMapSize(ShadowQuality quality) { return sunShadowSize(quality) / 8 * 9; }
constexpr int lampShadowSize(ShadowQuality quality) { return sunShadowSize(quality) / 4; }

// The defaults: MSAA 2x on, FXAA, TAA and FSR off. Also what deterministic runs (tools/regression.py) use.
struct AntialiasingSettings {
  // Samples per pixel of the 3D scene: 0 (off), 2, 4 or 8. Other numbers snap down to one of these; a GPU
  // without that count gives the next one it has. Shadow maps stay single-sample.
  int msaa = 2;
  // FXAA 3.11 on the tone mapped image (particles included), before the upscale and the final composite
  bool fxaa = false;
  // Temporal antialiasing (taa.h), over the others
  bool taa = false;
  // How much what TAA softens is sharpened back, 0 (not at all) to 1
  float taaSharpness = 0.5f;
  // AMD FidelityFX Super Resolution 1 (EASU upscale + RCAS sharpening) instead of the plain linear stretch, used while
  // the render scale is below 1; at 1 or above it does nothing
  bool fsr = false;
  // RCAS sharpening attenuation in stops, kMinFsrSharpness to kMaxFsrSharpness: 0 is the sharpest, each stop halves the
  // strength (2 is subtle). AMD's default is 0.2.
  float fsrSharpness = 0.2f;
  DynamicResolutionSettings dynamicResolution;
};

// GameGraphics::setBrightness
constexpr float kMinBrightness = 0.5f;
constexpr float kMaxBrightness = 1.5f;
constexpr float kMinFsrSharpness = 0.0f;
constexpr float kMaxFsrSharpness = 2.0f;
