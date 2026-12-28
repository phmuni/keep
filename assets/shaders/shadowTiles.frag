#version 460
// Into tiles of a shadow map, over what they had: what a kept map shows at the same place, or nothing (as far as it
// goes)

#include "textures.glsl"

layout(push_constant, scalar) uniform Push {
  Texture kept; // none: nothing
  int layer;
} push;

void main() {
  gl_FragDepth = push.kept.id == 0u
                     ? 1.0
                     : texelFetch(sampler2DArrayOf(push.kept), ivec3(ivec2(gl_FragCoord.xy), push.layer), 0).r;
}
