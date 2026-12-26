#version 460
// Final pass: the display image (tone mapped scene and particles) plus the bloom, onto the screen, with its
// colors graded (GRADED)

#include "textures.glsl"
#include "display.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

layout(push_constant, scalar) uniform Push {
  Texture display;
  Texture bloom; // none: without it
  float bloomStrength;
  int gammaCorrect;
  Grading grading; // GRADED
} push;

void main() {
  vec3 color = textureLod(sampler2DOf(push.display), uv, 0.0).rgb;
  const bool blooms = push.bloom.id != 0u;
  const vec3 bloom = blooms ? textureLod(sampler2DOf(push.bloom), uv, 0.0).rgb * push.bloomStrength : vec3(0.0);
#ifdef GRADED
  if (push.gammaCorrect == 1) {
    outColor = vec4(graded(push.grading, min(pow(color, vec3(2.2)) + bloom, 1.0), uv), 1.0);
    return;
  }
#endif
  if (blooms)
    color = withBloom(push.gammaCorrect, color, bloom);
  color = clamp(color, 0.0, 1.0);
#ifdef GRADED
  color = graded(push.grading, pow(color, vec3(2.2)), uv);
#endif
  outColor = vec4(color, 1.0);
}
