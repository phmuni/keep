#pragma once
// One drawing of the scene: a frame of the active camera, or a probe's capture of the six faces around it.
// RenderSystem keeps what lasts between frames; this holds what one drawing decides (the view, the lights, the sky,
// what each pass draws) and is gone after it. Its steps are in draw(), in order:
//   renderFrame.cpp         the view, what every pass is given, the depth prepass, the capture's faces and what comes
//                           after the scene
//   renderFrameShadows.cpp  what casts shadows, and the lamps' maps
//   renderFrameSun.cpp      the sun's
//   renderFrameSky.cpp      the sky, the fog and the light they give, with what the areas change
//   renderFrameDraws.cpp    the scene's pass: opaque parts, terrain, decals, impostors, transparency; what moved

#include "components/camera.h"
#include "rendering/shaderTypes.h"
#include "systems/app/cameraSystem.h"
#include "systems/app/stateSystem.h"
#include "systems/render/lightSystem.h"
#include "systems/render/particleSystem.h"
#include "systems/render/renderHelpers.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/transformSystem.h"
#include <functional>

class RenderSystem::Frame {
public:
  Frame(RenderSystem &system, SystemManager &systemManager, ComponentManager &componentManager, ProbeCapture *capture);
  void draw();

private:
  RenderSystem &system;
  SystemManager &systemManager;
  ComponentManager &componentManager;
  ProbeCapture *const capture; // null for the camera's view
  Renderer &renderer;
  TransformSystem &transformSystem;
  LightSystem &lightSystem;
  CameraSystem &cameraSystem;
  ResourceSystem &resourceSystem;
  StateSystem &state;
  const ResolvedAreaEnvironment &areas; // what the areas around the camera change

  // The view. A capture sets it for each face of its cube
  Entity cameraEntity = -1; // CameraSystem::viewId: another is another view
  Camera camera;
  glm::mat4 view{1.0f}, projection{1.0f};
  glm::mat4 unjitteredProjection{1.0f};
  glm::vec3 eye{0.0f};
  Frustum frustum{glm::mat4(1.0f)};
  glm::ivec2 size{1}; // of the picture
  bool taa = false;
  bool shadowsEnabled = false;
  bool gammaCorrect = false;
  bool wireframe = false;
  bool lodView = false; // each model in the color of its level of detail
  ParticleSystem::Seen particlesSeen;
  bool trailsSeen = false;

  bool begin(); // false when there is no camera to draw from
  void placeJoints();
  void findVisible();
  void drawCapture();
  void drawCubeFaces(gpu::Texture cube);
  void drawView();
  void prepareDepth(shaders::FrameData &data);
  void drawPrepass(glm::ivec2 target, uint64_t pass);
  void traceReflections();
  void drawFog(uint64_t pass);
  void resolveTaa(const shaders::FrameData &data);
  void finish(const shaders::FrameData &data);

  // What everything drawn from the view is given: the camera, the lights, the shadows and the sky
  shaders::FrameData viewData();
  uint64_t joints = 0; // the address of the frame's
  uint64_t probes = 0; // and of its cubemaps

  // --- The shadows ---

  struct SunShadow {
    bool active = false;
    gpu::Texture maps;
    shaders::CascadeData cascades[EngineConfig::SHADOW_CASCADES];
  } sunShadow;
  // What can cast one this frame, gathered once for all the maps (the sun's cascades, 6 for each lamp). Each map takes
  // what reaches it, as detailed as it can show.
  struct ShadowCaster {
    const SceneModel *placed = nullptr;
    glm::vec3 center{0.0f}; // of the sphere around it, in the world: as it is posed, if it is
    float radius = 0.0f;
    int firstJoint = -1;
    bool restless = false; // drawn with a shader of its own: what that makes of it can change with nothing told here
    bool loose = false;    // its shader can take it out of its sphere
    bool moving = false;   // or has just been: see tellWhatMoves
    bool inParts = false;  // some parts are hidden or have a shader of their own
    int picked = -1;       // for Casting::Picked: the level of detail it is drawn at, -1 when it is not
    uint64_t place = 0;    // where it is, and its pose; and all that its shadow depends on (hashShadowCasters)
    uint64_t hash = 0;
  };
  std::vector<ShadowCaster> casters;
  bool castersGathered = false;
  bool castersHashed = false;
  bool motionTold = false;
  void drawShadows();
  void gatherShadowCasters();
  void boundPose(ShadowCaster &caster) const;
  void hashShadowCasters();
  void tellWhatMoves();
  int shadowLevel(const ShadowCaster &caster, float texel) const;
  float lampTexel(const PointShadowCaster &lamp, const ShadowCaster &caster) const;
  template <typename Fn> void forEachCastingRange(const ShadowCaster &caster, int level, Fn &&fn) const;
  // The sun's, in renderFrameSun.cpp
  struct SunCascade;
  void drawSunShadow(float aspect);
  TileRect wantSunTiles(SunCascade &cascade);
  void drawSunTiles(SunCascade &cascade, const std::vector<TileRect> &rects);
  void drawMovingShadows(SunCascade &cascade);
  void drawWholeCascade(SunCascade &cascade);
  void followSun(const glm::vec3 &light, const SunCascade *wide, bool (&follows)[EngineConfig::SHADOW_CASCADES]);
  void drawTurnedCasters(const SunCascade &seen, float reach);
  static bool castsInto(const Frustum &seen, const ShadowCaster &caster);
  void drawPointShadows(const std::vector<PointShadowCaster> &lamps);
  void lampSignatures(const PointShadowCaster &lamp, const Frustum (&faces)[6], LampShadowFace (&wanted)[6]) const;
  gpu::Texture lampShadows; // which of the two sets is seen
  // Picked: those marked so, and the ground or not
  enum class Casting { All, Still, Moving, Picked, PickedAndGround };
  void drawCasters(const glm::mat4 &viewProjection, const Frustum &seen, const glm::vec3 &from,
                   const std::function<float(const ShadowCaster &)> &texelAt, Casting which = Casting::All,
                   const Frustum *whole = nullptr);

  // --- The lights ---

  std::vector<shaders::LightData> sunLights; // the directional ones
  float plainAmbient = 0.0f;                 // see shaders::FrameData
  void prepareLights();

  // --- The sky, and what it gives the scene's lighting ---

  shaders::FogData fog;
  glm::vec3 ambient{0.0f}; // added to every lit surface, times its color
  VolumetricFog air;       // enabled: it is drawn this frame
  glm::vec3 skyColor{0.0f};
  bool skyFound = false;
  std::string iblImage; // the sky's panorama, when it lights the scene
  glm::vec3 iblColor{0.0f};
  float iblStrength = 0.0f;
  float skyBlend = 0.0f; // from the first of these two to the second
  // One of the two skies blended at the border of an area: what it lights the scene with, and how it is drawn
  struct SkySlot {
    shaders::SkyLightData light;
    shaders::Sky drawn;   // no panorama: the color behind everything
    std::string areaPath; // whose it is, when it is an area's
  } skies[2];

  BlendedExposure exposure;
  ColorGrading grading;

  glm::vec3 toScene(const glm::vec3 &color) const { return gammaCorrect ? glm::pow(color, glm::vec3(2.2f)) : color; }
  void readSky();
  void blendAreas();
  void blendAreaFog();
  void lightFromSky();
  SkySlot sceneSky() const;
  static SkySlot areaSky(const AreaSkyEntry &entry, const std::string &path, float intensity, float rotation,
                         float strength);
  void blendSkies();
  glm::vec3 skyAverage() const;
  void drawSky();
  void drawGrid();

  // --- Ambient occlusion, reflections and refraction ---

  SsaoSettings ssao;       // the scene's Skybox, if it has one, sets radius and intensity
  bool ssrEnabled = false; // only a scene whose Skybox asks for SSR gets it (and the player must allow it)
  SsrSettings ssr;
  bool ssrWanted = false;
  bool prepassRan = false;
  bool aoActive = false, ssrActive = false; // ready for the scene's pass
  bool showsAo = false, showsSsr = false;   // alone, in place of the picture

  // --- The draws ---

  bool anyBlend = false; // some material blends
  void gatherOpaque();
  bool isBlend(uint32_t material);
  void addMotion(const SceneModel &placed, const shaders::Instance &instance);
  shaders::Instance instanceOf(const SceneModel &placed);

  // How runs of parts are drawn
  struct RunStyle {
    SurfacePass surface = SurfacePass::Lit;
    SurfacePass cutting = SurfacePass::Lit;      // of a surface shader that may cut parts of it away
    SurfacePass cutOut = SurfacePass::LitCutOut; // of a material whose alpha does
    gpu::Blend blend = gpu::Blend::None;
    bool keepsAll = false;  // cut-outs are drawn whole: the depth there is already only of what is not cut out
    bool coverage = false;  // the edges of cut-out surfaces are smoothed by alpha-to-coverage
    bool frontOnly = false; // what is double-sided too
    bool edges = false;
    bool mirrors = false; // very smooth ones trace their own reflections (SurfacePass::LitMirror)
  };
  uint32_t tintOf(const DrawPart &part); // for shaders::Draw
  void drawRuns(const std::vector<DrawRun> &runs, size_t from, size_t to, uint64_t pass, const RunStyle &style);

  void drawScene(const shaders::FrameData &data, uint64_t pass);
  void drawOpaque(uint64_t pass);
  void drawGrass(uint64_t pass);
  void drawTerrains(uint64_t pass, SceneShader whole, const glm::vec3 &from, const Frustum &seen, bool edges);
  void drawDecals(uint64_t pass);
  void drawImpostors(uint64_t pass, const Shader &shader, bool fading, bool coverage);
  bool anyImpostor(bool fading) const;
  void drawMotion(shaders::FrameData data);

  // A part that blends with what is behind it
  struct TransparentDraw {
    DrawPart part;
    float distance;
    float opacity;
  };
  std::vector<TransparentDraw> softDraws, transparentDraws; // those that write their depth, and the others
  std::vector<shaders::Instance> transparentInstances;
  bool mirrorsSeen = false;      // an opaque one traces its own reflections (Material::isMirror)
  bool opaqueCopyWanted = false; // one of them reflects or refracts what is behind it
  bool refractionWanted = false;
  bool softEdgeSeen = false;   // one of them asks how deep what is under it is (Material::getSoftEdge)
  bool stillWaterSeen = false; // and reflects the last frame
  bool isStillWater(uint32_t material);
  void gatherTransparent();
  bool wantsRefraction(uint32_t material);
  bool wantsReflections(uint32_t material); // in screen space
  void drawTransparent(std::vector<TransparentDraw> &draws, uint64_t pass, bool writesDepth);
  // The depth of those that hide more than half of what is behind them, for the depth of field: they are blurred by how
  // far they are, not by how far that is. None when there are none.
  gpu::Texture drawSeeThroughDepth(uint64_t pass);
  void prepareEdges();
};
