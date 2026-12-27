#version 460
// A particle is a square that faces the camera, a strip of two triangles. Its variants:
//   (none)     soft discs that add their color, of which there may be very many. Drawn after tone mapping, where the
//              fog's color is not theirs to mix toward, so they fade out into the fogged scene behind them instead.
//   PICTURES   each has a picture, or a disc, and adds or covers
//   SCENE      and is part of the HDR scene: it is lit, glows and takes the fog's color
//
// With a point-mass gravitational lens (see GravityLens) they are drawn twice: the primary images, and the secondary ones
// on the opposite side of the lens.

#include "textures.glsl"
#include "frame.glsl"
#include "lens.glsl"

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vCorner; // from -1 to 1
#ifdef PICTURES
#define VARYING out
#include "particleVaryings.glsl"
#endif

struct Particle {
  vec3 position;
  vec4 color;
  float size;
};
layout(buffer_reference, scalar) readonly buffer Particles { Particle at[]; };
struct ParticlePicture {
  float angle; // radians
  uint cell; // of the texture's sheet, from the top left
  uint look; // that of its emitter
};
layout(buffer_reference, scalar) readonly buffer Pictures { ParticlePicture at[]; };
struct ParticleLook {
  Texture texture;
  uint sheet; // its columns, its rows in the next byte, and the flags in the one after
  float softness;
  float glow;
  uint probes;
};
layout(buffer_reference, scalar) readonly buffer Looks { ParticleLook at[]; };
layout(buffer_reference, scalar) readonly buffer Order { uint at[]; };

layout(push_constant, scalar) uniform Push {
  Frame pass;
  Particles particles;
  Pictures pictures;
  Looks looks;
  Order order; // with `ordered`: the numbers of the particles as they are drawn
  float scale;      // the render scale: sizes are in pixels of a picture that is not scaled
  float lensRadius; // Schwarzschild radius, 0: no lens
  vec3 lensPosition;
  float lensMaxMagnification;
  int count; // of particles
  int ordered;
} push;
#define frame push.pass.data
#ifdef SCENE
#include "numbers.glsl"
#include "particleLight.glsl"
#endif

const float LARGEST = 511.0; // in pixels
#ifdef PICTURES
const uint PARTICLE_ADDS = 1u, PARTICLE_LIT = 2u; // kParticleAdds, kParticleLit
#endif

void main() {
#ifdef PICTURES // both images of one before the next, which may be nearer and cover them
  const int images = push.lensRadius > 0.0 ? 2 : 1, place = gl_InstanceIndex / images;
  const int number = push.ordered == 1 ? int(push.order.at[place]) : place;
  const bool secondary = gl_InstanceIndex % images == 1;
#else
  const int number = gl_InstanceIndex % push.count;
  const bool secondary = gl_InstanceIndex >= push.count;
#endif
  const Particle particle = push.particles.at[number];
  vCorner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 2.0 - 1.0;
  vColor = vec4(0.0);
#ifdef PICTURES
  const ParticlePicture picture = push.pictures.at[number];
  const ParticleLook look = push.looks.at[picture.look];
  const uint flags = look.sheet >> 16;
  vTexture = look.texture.id;
  vFrame = vec4(0.0, 0.0, 1.0, 1.0);
  vRead = vec3(0.0);
  vCovers = (flags & PARTICLE_ADDS) != 0u ? 0.0 : 1.0;
  vDepth = 0.0;
  vSoftness = look.softness;
  vLight = vec3(0.0);
  vFogged = 0.0;
  vBlurred = 0.0;
#endif
  gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // nowhere

  vec4 seen = frame.view * vec4(particle.position, 1.0);
  float magnification = 1.0;
  if (push.lensRadius > 0.0) {
    const vec3 lens = (frame.view * vec4(push.lensPosition, 1.0)).xyz;
    const float lensDepth = -lens.z, depth = -seen.z;
    if (lensDepth > 0.0 && depth > lensDepth) {
      // Where it is on the lens plane, from the lens
      const vec2 beta = seen.xy * (lensDepth / depth) - lens.xy;
      const float b = max(length(beta), 1e-4);

      // Thin-lens Einstein radius on the lens plane: grows with the distance behind the lens
      const float einstein2 = 2.0 * push.lensRadius * (depth - lensDepth) * lensDepth / depth;
      const float root = sqrt(b * b + 4.0 * einstein2), side = secondary ? -1.0 : 1.0;
      const float u = b / max(sqrt(einstein2), 1e-4);
      magnification = min((u * u + 2.0) / (2.0 * u * sqrt(u * u + 4.0)) + 0.5 * side, push.lensMaxMagnification);

      // Back from the lens plane to the particle's own depth, so depth testing still works
      seen.xy = (lens.xy + beta / b * 0.5 * (b + root * side)) * (depth / lensDepth);
    } else if (secondary) {
      return; // not behind the lens: there is no secondary image
    }
  }
  if (seen.z >= 0.0)
    return; // behind the camera

  // Lensing keeps surface brightness: magnified images grow, demagnified ones fade
  float fade = throughAir(frame.air, frame.eye, particle.position);
#ifdef SCENE
  vFogged = 1.0 - throughFog(frame.fog, length(seen.xyz));
#else
  fade *= throughFog(frame.fog, length(seen.xyz));
#endif
  vec3 color = particle.color.rgb;
#ifdef SCENE
  // In light already, as the picture's own is to be (a power of a product is that of each): it is the same all over the
  // particle, and the pixels are many. (What a script gave may be below 0, or past what the scene can hold.)
  color = toLinear(frame.gammaCorrect, clamp(color, 0.0, 1000.0));
#endif
  vColor = vec4(color, particle.color.a * min(magnification, 1.0) * fade);
  float size = clamp(particle.size * sqrt(max(magnification, 1.0)) * (300.0 / -seen.z) * push.scale, 1.0, LARGEST);
  // Out of focus it is as much light, spread over a larger square
  const float blur = abs(blurRadius(frame.lens, -seen.z)), focused = size;
  size = min(sqrt(size * size + 4.0 * blur * blur), LARGEST);
  vColor.a *= focused * focused / (size * size);
  gl_Position = frame.projection * seen;
  vec2 corner = vCorner;
#ifdef PICTURES
  vDepth = -seen.z;
  vBlurred = min(2.0 * blur / size, 1.0);
  if (vTexture != 0u) {
    const uvec2 sheet = uvec2(look.sheet & 0xffu, (look.sheet >> 8) & 0xffu);
    const uvec2 at = uvec2(picture.cell % sheet.x, picture.cell / sheet.x);
    vFrame.zw = 1.0 / vec2(sheet);
    vFrame.xy = vec2(at.x, sheet.y - 1u - at.y) * vFrame.zw; // pictures are kept bottom row first
    // The level whose texels are about a pixel, but none where a frame is under 4 texels across: compressed textures
    // keep blocks of 4 x 4, which would mix it with the next. The filter reads half a texel around, which at the frame's
    // edge would be the next frame's too (or, of one picture, its other side's).
    const vec2 texels = vec2(textureSize(look.texture, 0)) * vFrame.zw;
    const float longer = max(texels.x, texels.y);
    const float most = floor(max(log2(min(texels.x, texels.y) / 4.0), 0.0));
    vRead.x = clamp(log2(longer * max(blur, 1.0) / size), 0.0, most);
    vRead.yz = min(0.5 * exp2(ceil(vRead.x)) / texels, 0.5);
    corner *= texels / longer; // the size is of the longer side
  }
  const float c = cos(picture.angle), s = sin(picture.angle);
  corner = vec2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);
#ifdef SCENE
  vLight = vec3(look.glow);
  if ((flags & PARTICLE_LIT) != 0u) {
    // As round as a ball, so a puff is brighter on the side a light is; the light and its shadow are those at its middle
    const vec3 facing = normalize(vec3(corner, 1.0)) * mat3(frame.view); // (the inverse of a rotation)
    const vec2 across = gl_Position.xy / gl_Position.w * 0.5 + 0.5;
    vLight += particleLight(particle.position, facing, across, vDepth, look.probes);
  }
#endif
#endif
  gl_Position.xy += corner * size * frame.pixel * gl_Position.w;
}
