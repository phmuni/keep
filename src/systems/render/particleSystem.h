#pragma once
// Particle emitter system for creating and managing particle systems.

#include "components/particleEmitter.h"
#include "foundation/ecs/componentManager.h"
#include "foundation/ecs/systemManager.h"
#include "rendering/renderer.h"
#include "rendering/resources/shader.h"
#include "rendering/shaderTypes.h"
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class Cubemaps;
class ResourceSystem;

class ParticleSystem : public BaseSystem {
public:
  ParticleSystem(ComponentManager &cm) : m_componentManager(cm) {}
  ~ParticleSystem() = default;

  void update(float deltaTime);
  // Emits `count` particles of an entity's emitter right now, whether it is active or not (an inactive emitter that
  // bursts is the one-shot effect: explosions, sparks). Stops at the emitter's maxParticles; returns how many it made.
  int burst(Entity entity, int count);
  // Removes every particle of the entity's emitter at once
  void clear(Entity entity);
  // What there is to draw
  struct Seen {
    bool scene = false;   // particles that are part of the HDR scene (ParticleEmitter::inScene)
    bool display = false; // others, over the tone mapped picture
    bool soft = false;    // Stage::SoftDisplay has some of those
    bool lit = false;     // some of the scene's are lit
    bool any() const { return scene || display; }
  };
  Seen seen();
  bool anyVisible() { return seen().any(); }
  // Loads the pictures the emitters name that are not loaded yet. Outside a pass, before draw.
  void loadTextures(ResourceSystem &resources);
  // Lets go of those no emitter names any more, and tells `resources` so
  void forgetUnusedPictures(ResourceSystem &resources);
  // Calls visit(texture) with each one it has
  template <typename Visit> void forEachTexture(Visit visit) const {
    for (const auto &[path, picture] : m_pictures)
      if (picture.texture)
        visit(picture.texture);
  }
  // The frame of its emitter's sheet a particle shows now
  static int frameOf(const ParticleEmitter &emitter, const Particle &particle);
  struct View {
    uint64_t pass = 0; // the address of its shaders::FrameData, whose opaqueDepth is the scene's
    glm::vec3 eye{0.0f}, forward{0.0f, 0.0f, -1.0f};
    float scale = 1.0f; // how large the picture is, 1 being the size particles are measured in
    const Cubemaps *cubemaps = nullptr;
  };
  // The passes they are drawn in: over the scene, without a depth attached; over the tone mapped picture, with the
  // scene's; and over that, without one again, for those that fade out near what is behind them
  enum class Stage { Scene, Display, SoftDisplay };
  // In the open pass. Where any of a stage covers what is behind it (no additiveBlending), all of the scene's or of the
  // display's particles are drawn together, the farthest first; those that only add need no order.
  void draw(Renderer &renderer, const View &view, Stage stage);

private:
  ComponentManager &m_componentManager;
  // Made when first needed: the soft discs that add their color, and all others by the stage they are drawn in
  std::optional<Shader> m_shader, m_pictureShaders[3];
  struct Picture {
    gpu::Texture texture;
    bool used = false;
  };
  std::unordered_map<std::string, Picture> m_pictures; // by ParticleEmitter::texture
  struct Placed {
    uint32_t nearness; // sorts the farthest first
    uint32_t place;    // in m_unsorted
  };
  // Kept, so that steady-state drawing does not allocate
  std::vector<Placed> m_order, m_orderScratch;
  std::vector<std::pair<shaders::Particle, shaders::ParticlePicture>> m_unsorted;

  // How the emitters of the scene, or of the display, are drawn
  struct Plan {
    bool any = false;
    bool sorted = false; // something covers what is behind it
    bool soft = false;
    bool lit = false;
  };
  Plan plan(bool inScene);
  // Without a picture of its own nor anything else the simplest shader lacks
  bool isPlain(const ParticleEmitter &emitter) const;
  void drawPlain(Renderer &renderer, shaders::ParticlePush push, uint32_t images);
  void drawPictures(Renderer &renderer, const View &view, shaders::ParticlePush push, uint32_t images, Stage stage,
                    bool sorted);
  void sortFarthestFirst();
  void emitParticles(ParticleEmitter &emitter, Entity entity, const glm::vec3 &origin, float deltaTime);
  // Makes `count` particles (fewer when the emitter is full)
  int spawnParticles(ParticleEmitter &emitter, Entity entity, const glm::vec3 &origin, int count);
  void updateParticles(ParticleEmitter &emitter, Entity entity, float deltaTime);
};
