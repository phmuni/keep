// How blurred each pixel of the picture is, for the steps of the depth of field that read its depth. What sees it has
// a `push` with depth, seeThrough (none: 0), depthInfo and lens.

#include "textures.glsl"
#include "depth.glsl"
#include "lens.glsl"

// (see blurRadius; past the edges as at them)
float blurAt(ivec2 pixel) {
  const ivec2 at = clamp(pixel, ivec2(0), textureSize(sampler2DOf(push.depth), 0) - 1);
  float depth = texelFetch(sampler2DOf(push.depth), at, 0).r;
  if (push.seeThrough.id != 0u) // the nearer of the two
    depth = min(depth, texelFetch(sampler2DOf(push.seeThrough), at, 0).r);
  return blurRadius(push.lens, viewDepth(push.depthInfo, depth));
}
