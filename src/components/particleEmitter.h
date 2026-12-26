#pragma once
// Particle emitter component for creating and managing particle systems.

#include <glm/glm.hpp>
#include <string>
#include <vector>

struct Particle {
  glm::vec3 position{0.0f};
  glm::vec3 velocity{0.0f};
  glm::vec4 color{1.0f};
  float life = 0.0f;
  float maxLife = 1.0f;
  float size = 0.1f;
  float angle = 0.0f; // radians its picture is turned, and how fast it turns
  float spin = 0.0f;
  int firstFrame = 0; // of the emitter's sheet

  Particle() = default;
};

enum class EmissionShape {
  Cone = 0,
  Sphere = 1,
  Box = 2,
  Ring = 3, // flat annulus on the XZ plane (accretion disks, planetary rings)
};

struct ParticleEmitter {
  float emitRate = 10.0f;
  EmissionShape emissionShape = EmissionShape::Cone;
  bool emitTangentially = false;
  float tangentVariance = 0.0f;
  float particleLifetime = 2.0f;
  float speed = 2.0f;
  float speedVariance = 0.5f;
  float size = 0.15f;
  float sizeDecay = 1.0f;
  glm::vec3 gravity = glm::vec3(0.0f, -1.0f, 0.0f);
  glm::vec4 startColor = glm::vec4(1.0f, 0.8f, 0.2f, 1.0f);
  glm::vec4 endColor = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
  glm::vec3 emitDirection = glm::vec3(0.0f, 1.0f, 0.0f);
  glm::vec3 offset = glm::vec3(0.0f);
  float spread = 0.5f;
  float sphereRadius = 1.0f;
  bool sphereSurfaceOnly = false; // spawn on the sphere's surface instead of inside it
  float ringInnerRadius = 1.0f;
  float ringOuterRadius = 2.0f;
  float ringThickness = 0.0f; // half-height of the ring along Y
  glm::vec3 boxHalfExtents = glm::vec3(1.0f);
  int maxParticles = 500;
  bool active = true;
  bool additiveBlending = true;

  // The picture on each particle, relative to assets/; none: a soft disc. Times the color. It
  // may be a sheet of columns x rows frames, read from the top left, a row at a time.
  std::string texture;
  int columns = 1, rows = 1;  // 1 to kMaxSheetSide
  float frameRate = 0.0f;     // frames per second, over and over; 0: all of them once in the particle's life
  bool randomFrame = false;   // each starts on a frame of its own, and with no frameRate stays on it
  float angleVariance = 0.0f; // each is made turned by up to this many degrees, either way
  float spinVariance = 0.0f;  // and goes on turning by up to this many degrees a second, either way
  static constexpr int kMaxSheetSide = 64;

  // Drawn as they are, over the finished picture, unless one of these puts them in the scene, where bright ones bloom
  bool lit = false;  // the scene's lights, shadows and sky fall on it
  float glow = 0.0f; // light it gives off, times its color: 1 shows about that color, more blooms
  bool inScene() const { return lit || glow > 0.0f; }
  float softness = 0.0f; // it fades out over this distance to what is behind it, instead of ending in a line there

  bool attractMode = false;
  bool attractPointRelative = false;
  glm::vec3 attractPoint = glm::vec3(0.0f);
  float attractStrength = 0.0f;
  float tangentStrength = 0.0f;
  float resetRadius = 0.0f;
  bool enableRecycling = true;
  bool distBasedColor = false;
  float colorRadius = 1.0f;
  float friction = 0.0f;

  float emitAccumulator = 0.0f;
  std::vector<Particle> particles;

  ParticleEmitter() = default;
};