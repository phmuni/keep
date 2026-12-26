#version 460
// One depth drawn into another of a different size: not every GPU can blit depth. The nearest texel, never a mix of two

#include "textures.glsl"

layout(location = 0) in vec2 uv;

layout(push_constant, scalar) uniform Push { Texture image; } push;

void main() {
  const ivec2 size = textureSize(push.image, 0);
  gl_FragDepth = texelFetch(sampler2DOf(push.image), min(ivec2(uv * vec2(size)), size - 1), 0).r;
}
