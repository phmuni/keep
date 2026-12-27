#version 460
// Depth of field (see depthOfField.h), last step: what is in focus as the scene has it, and the rest from what was
// gathered at half its size

#include "textures.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

layout(push_constant, scalar) uniform Push {
  Texture scene;
  Texture depth;
  Texture seeThrough;
  Texture blurred; // dofGather.comp's
  vec2 depthInfo;  // viewDepth's
  vec2 lens;
  vec2 spread; // between the samples that were gathered, as a share of the picture
} push;

#include "dofDepth.glsl"

void main() {
  const ivec2 pixel = ivec2(gl_FragCoord.xy);
  const vec3 scene = texelFetch(sampler2DOf(push.scene), pixel, 0).rgb;
  // Behind the focus the least blurred around it says: the smooth edge of what is in focus is half on the pixels there
  const vec4 around = abs(vec4(blurAt(pixel + ivec2(1, 0)), blurAt(pixel - ivec2(1, 0)), blurAt(pixel + ivec2(0, 1)),
                               blurAt(pixel - ivec2(0, 1))));
  const float own = blurAt(pixel), least = min(min(around.x, around.y), min(around.z, around.w));
  const float blur = smoothstep(0.5, 2.5, own < 0.0 ? -own : min(own, least));
  const vec4 a = textureLod(sampler2DOf(push.blurred), uv + push.spread * vec2(1.0, 0.5), 0.0);
  const vec4 b = textureLod(sampler2DOf(push.blurred), uv + push.spread * vec2(-0.5, 1.0), 0.0);
  const vec4 c = textureLod(sampler2DOf(push.blurred), uv + push.spread * vec2(-1.0, -0.5), 0.0);
  const vec4 d = textureLod(sampler2DOf(push.blurred), uv + push.spread * vec2(0.5, -1.0), 0.0);
  const vec4 blurred = (a + b + c + d) * 0.25;
  outColor = vec4(mix(scene, blurred.rgb, blur + blurred.a * (1.0 - blur)), 1.0);
}
