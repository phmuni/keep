#version 460
// A soft disc, or a frame of the emitter's texture. The variants are those of particle.vert, and READS_DEPTH: hidden
// by what the depth texture has, and softly, where no depth is attached

#include "textures.glsl"

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vCorner;
layout(location = 0) out vec4 outColor; // PICTURES: the color is times the alpha already, which is 0 where it only adds

#ifdef PICTURES
#include "frame.glsl"
#include "depth.glsl"
#define VARYING in
#include "particleVaryings.glsl"
layout(push_constant, scalar) uniform Push { Frame pass; } push;
#define frame push.pass.data

void main() {
  vec4 color = vColor;
#ifdef READS_DEPTH
  const float behind = textureLod(sampler2DOf(frame.opaqueDepth), gl_FragCoord.xy * frame.pixel, 0.0).r;
  const float gap = viewDepth(vec2(frame.projection[2][2], frame.projection[3][2]), behind) - vDepth;
  if (gap <= 0.0)
    discard;
  if (vSoftness > 0.0)
    color.a *= min(gap / vSoftness, 1.0);
#endif
  if (vTexture != 0u) {
    const vec2 across = clamp(vCorner * 0.5 + 0.5, vRead.yz, 1.0 - vRead.yz);
    vec4 picture = textureLod(Texture(vTexture), vFrame.xy + across * vFrame.zw, vRead.x);
#ifdef SCENE
    picture.rgb = toLinear(frame.gammaCorrect, picture.rgb);
#endif
    color *= picture;
    if (vBlurred > 0.0) { // a blurred picture reaches the edges of its square, which are not to be seen
      const vec2 inside = 1.0 - abs(vCorner);
      color.a *= smoothstep(0.0, vBlurred, min(inside.x, inside.y));
    }
  } else {
    color.a *= smoothstep(1.0, 0.4, length(vCorner));
  }
#ifdef SCENE
  color.rgb = min(color.rgb * vLight, 60000.0); // (more than the scene can hold would spread with the bloom)
  color.rgb = mix(color.rgb, frame.fog.color * vCovers, vFogged);
#endif
  color.a = clamp(color.a, 0.0, 1.0);
  outColor = vec4(color.rgb * color.a, color.a * vCovers);
}
#else
void main() {
  const float away = length(vCorner);
  if (away > 1.0)
    discard;
  outColor = vec4(vColor.rgb, vColor.a * smoothstep(1.0, 0.4, away));
}
#endif
