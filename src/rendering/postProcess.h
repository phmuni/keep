#pragma once
// HDR rendering and its post-processing. Lit geometry renders into a floating-point target, so lighting can go past
// 1.0. beginDisplay tone maps it into a display target, where particles draw in display space (their colors and
// additive blending were tuned there), hidden behind the scene's depth; finish adds the bloom of the HDR scene onto the
// screen.
//
// A frame:
//   the scene's pass (multisampled when MSAA is on: resolved as it ends) -> what is laid over it (fog, depth of
//   field, TAA, the particles that are lit or glow) ->
//   the exposure, metered from it when it is automatic ->
//   the display's pass (exposed, tone mapping, then particles) -> [FXAA] -> [FSR: EASU, RCAS] ->
//   composite with the bloom of the HDR scene and the color grading, onto the screen.
// The bloom is added after the upscale, at screen size: it is soft light that the sharpening should not touch.

#include "foundation/pictureLook.h"
#include "gpu/owned.h"
#include "rendering/resources/shader.h"
#include <glm/glm.hpp>
#include <vector>

class PostProcess {
public:
  struct Settings {
    bool bloom = true;
    float bloomStrength = 0.06f;
    float bloomThreshold = 1.0f;
    bool gammaCorrect = true; // tone map and encode for display; off for the old, non-linear look
    bool fxaa = false;
    bool drawnOver = true; // something (particles) draws over the tone mapped image, hidden behind the scene's depth
    bool fsr = false;      // EASU + RCAS instead of the linear stretch, when the render size is below the screen's
    float fsrSharpness = 0.2f; // RCAS, in stops (0 sharpest)
    float sharpening = 0.0f;   // of the tone mapped image, 0 to 1; not when FSR upscales, which sharpens by itself
    BlendedExposure exposure;
    ColorGrading grading;
    float brightness = 1.0f; // the player's, over the grading: above 1 lifts what is dark, black and white stay
    float seconds = 0.0f;    // since the last frame, for the automatic exposure
  };

  // Compiles what every frame draws with
  void init();
  void shutdown();

  // (Re)creates the targets: the scene and its depth at `size` (the render size), and the final pass onto the screen at
  // `displaySize`, which is only different when the render scale is not 1. Cheap when neither size nor the sample count
  // has changed. `samples` is the MSAA sample count (0 or 1 for none), or the next count the GPU has; samples() tells
  // what was used.
  void resize(glm::ivec2 size, glm::ivec2 displaySize, int samples);
  // Where the final pass draws on the screen: the lower-left corner of the display's rectangle, in pixels. 0, 0 for the
  // whole window.
  void setOutputOrigin(glm::ivec2 origin) { m_outputOrigin = origin; }
  // The MSAA sample count in use (0: the scene renders single-sampled)
  int samples() const { return m_samples; }

  // --- The scene's pass ---

  // What the frame does with the scene besides drawing it once: what is not asked for is not kept
  struct SceneUse {
    bool readsDepth = false;         // something after it reads the depth (sceneDepth), or draws behind it
    bool interrupted = false;        // interruptScene() will be called
    bool keepsPreviousDepth = false; // previousSceneDepth() has the last frame's depth
    bool readsPreviousColor = false; // what previousSceneColor() was before it is read while the scene is drawn
  };
  // Opens it, cleared to `clearColor` (linear)
  void beginScene(const glm::vec3 &clearColor, const SceneUse &use);
  // Closes it, and goes on where it was. In between and after, what it returns is the color of what was drawn so far.
  gpu::Texture interruptScene();
  void resumeScene();
  void endScene();
  // The formats and samples it draws with, for pipelines made ahead
  gpu::PipelineDesc sceneFormats() const;

  // The HDR scene (RGBA16F), or what is shown in its place, and its depth (nearest). Single-sampled: with MSAA, what
  // the samples were resolved to. The color is the last frame's until the scene's pass ends. None before resize().
  gpu::Texture sceneColor() const { return m_shown ? m_shown : m_sceneColor.get(); }
  gpu::Texture sceneDepth() const { return m_sceneDepth; }
  gpu::Texture previousSceneDepth() const { return m_previousDepth; } // none: not kept, or of another size
  // The last frame's, for what is drawn before this one's: of the size it had, which a resize() since may have changed
  gpu::Texture previousSceneColor() const { return m_beforeResize ? m_beforeResize.get() : sceneColor(); }
  // What to show in place of the HDR scene (RGBA16F), optionally at display size (TAAU), until the next beginScene
  // `mayDrawOver`: nobody needs it as it is, so beginOverScene draws on it.
  void replaceScene(gpu::Texture color, bool mayDrawOver = false) {
    m_shown = color;
    m_mayDrawOver = mayDrawOver;
  }
  // Opens a pass over the scene as it is shown, before its bloom, with no depth attached (sceneDepth() can be read);
  // gpu::endPass closes it. What replaced the scene is copied first, unless it may be drawn over: the TAA goes on from
  // its own.
  // `verticesRead`: see gpu::PassDesc.
  void beginOverScene(bool verticesRead);

  // --- What is shown ---

  // Finds the exposure of the scene as it is shown now, before beginDisplay and in every frame
  void expose(const Settings &settings);
  // The next pictures are of another place: the automatic exposure is there at once, rather than getting used to it
  void restartExposure();

  // Opens the pass over the tone mapped scene, for what is drawn on top of it. With nothing to (Settings::drawnOver) it
  // may not be needed: false then, no pass is open, and finish does the tone mapping.
  bool beginDisplay(const Settings &settings);
  void endDisplay();
  // Opens another over what that one drew: with no depth attached, as beginOverScene, or with the one it had
  void beginOverDisplay(bool withDepth);
  // The display target's size: the render size, or the display's when TAAU replaced the scene
  glm::ivec2 displayTargetSize() const;
  // Bloom of the HDR scene and the display image's filters (FXAA, FSR), composed onto `screen`. `staysOpen`: the caller
  // ends that pass (gpu::endPass), after drawing more over it.
  void finish(const Settings &settings, const gpu::Target &screen, bool staysOpen = false);

private:
  // The textures and the light of a place may take a few frames to come in after a cut
  static constexpr int kExposureStarts = 8;

  glm::ivec2 m_size{0};
  glm::ivec2 m_displaySize{0}; // the screen's pixels, which the final pass fills
  glm::ivec2 m_outputOrigin{0};
  int m_samples = 0;
  SceneUse m_use;

  gpu::OwnedTexture m_sceneColor, m_sceneDepth; // what the scene is drawn into, or resolved to
  gpu::OwnedTexture m_beforeResize;             // the last frame's color, until this one's is drawn
  gpu::OwnedTexture m_previousDepth;            // takes turns with m_sceneDepth
  // As it was when interrupted, and until then the last frame's where it is read; takes turns with m_sceneColor
  gpu::OwnedTexture m_sceneSoFar;
  gpu::OwnedTexture m_samplesColor, m_samplesDepth; // with MSAA, what it is drawn into
  gpu::Texture m_shown;                             // see replaceScene
  bool m_mayDrawOver = false;
  gpu::OwnedTexture m_over; // its copy, see beginOverScene

  // Made when first needed
  gpu::OwnedTexture m_display;      // 8-bit, display values, of the size of what is shown
  gpu::OwnedTexture m_displayDepth; // when that is not the scene's
  gpu::OwnedTexture m_fxaa, m_upscaled, m_sharpened;
  std::vector<gpu::OwnedTexture> m_bloomDown, m_bloomUp; // half size, quarter size...
  gpu::OwnedTexture m_metered, m_meteredBefore;          // see exposure.glsl; they take turns
  int m_exposureStarts = kExposureStarts;                // frames left in which it does not take its time
  float m_fixedExposure = 1.0f;                          // when nothing is metered

  Shader m_tonemap, m_composite;
  Shader m_gradedTonemap, m_gradedComposite; // the same, for a scene with a ColorGrading
  Shader m_bloomDownsample, m_bloomUpsample, m_fxaaShader, m_easu, m_rcas, m_depthCopy, m_exposure;

  glm::ivec2 shownSize() const;
  void beginScenePass(gpu::Load load, const glm::vec3 &clearColor, bool last);
  bool fsrUpscales(const Settings &settings) const;
  bool straightToScreen(const Settings &settings) const;
  void drawTonemap(const Settings &settings, gpu::Texture bloom) const;
  gpu::Texture drawBloom(const Settings &settings);
};
