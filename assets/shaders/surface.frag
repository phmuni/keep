#version 460
// Everything lit: reads what the surface is like, then lights it. The output is linear HDR, which the composite pass
// brings to the screen. Its variants:
//   CUSTOM_SURFACE     a material's own shader has its say in between
//   CUT_OUT            parts of it are not there (alpha below a cutoff). Only with it is there a discard, which costs
//                      tile-based GPUs their hidden surface removal
//   MIRROR             traces its own reflections, the others read those of a smaller picture (ssr.frag)
//   TRANSPARENT        blended over the opaque picture, which it may reflect and refract
//   TERRAIN, IMPOSTOR, DECAL   what is not a model with a material
//   PREPASS            only the depth, and what the screen-space effects want to know of the surface
//   IMPOSTOR_CAPTURE   the pictures of a model for its impostor, unlit

#include "textures.glsl"
#include "numbers.glsl"
#ifdef CUSTOM_SURFACE
#define FRAGMENT_STAGE
#include "customSurface.glsl"
#endif
#include "frame.glsl"
#include "draw.glsl"

#define VARYING in
#ifdef IMPOSTOR
#include "impostor.glsl"
#else
#include "varyings.glsl"
#endif

#include "look.glsl"
#ifdef IMPOSTOR
#include "impostorLook.glsl"
#elif defined(TERRAIN)
#include "terrain.glsl"
#include "terrainLook.glsl"
#else
#include "materialLook.glsl"
#endif

#ifdef CUSTOM_SURFACE
#include "customLook.glsl"
#endif
#if !defined(TRANSPARENT) && !defined(IMPOSTOR_CAPTURE)
#include "wet.glsl"
#endif

#ifdef IMPOSTOR_CAPTURE
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outSurface;  // normal, how near the camera
layout(location = 2) out vec4 outMaterial; // roughness, metallic, occlusion
layout(location = 3) out vec4 outEmission;
struct CaptureData {
  vec4 depth;     // dot with a position: how near
  float emission; // 1 / the brightest
};
layout(buffer_reference, scalar) readonly buffer Capture { CaptureData data; };
#elif defined(PREPASS)
#include "octahedral.glsl"
// The normal in the camera's space (octahedral), the roughness (2 for unlit, which reflects nothing), the coverage
layout(location = 0) out vec4 outSurface;
#else
layout(location = 0) out vec4 outColor;
#include "lighting.glsl"
#include "environment.glsl"
#if defined(TRANSPARENT) || defined(MIRROR)
#include "transparency.glsl"
#endif
#endif

#if !defined(PREPASS) && !defined(IMPOSTOR_CAPTURE)
// Of the four around the pixel, the ambient occlusion of those at its own depth, so that it does not cross edges
float screenOcclusion() {
  if (frame.ambientOcclusion.id == 0u)
    return 1.0;
  const vec2 size = vec2(textureSize(sampler2DOf(frame.ambientOcclusion), 0));
  const vec2 at = gl_FragCoord.xy * frame.pixel * size - 0.5;
  const vec2 corner = floor(at + 1e-3); // at the render size it is a pixel, not a bit less
  const vec2 part = clamp(at - corner, 0.0, 1.0), middle = (corner + 1.0) / size;
  const vec4 found = textureGather(sampler2DOf(frame.ambientOcclusion), middle, 0);
  const vec4 depths = textureGather(sampler2DOf(frame.ambientOcclusion), middle, 1);
  const float depth = 1.0 / gl_FragCoord.w;
  const vec4 apart = (depths - depth) / (0.03 * depth + 0.03);
  const vec4 weights = vec4(1.0 - part.x, part.x, part.x, 1.0 - part.x) *
                           vec4(part.y, part.y, 1.0 - part.y, 1.0 - part.y) * exp(-apart * apart) + 1e-4;
  return dot(found, weights) / dot(weights, vec4(1.0));
}

// The screen-space reflection of a surface, blurred more the rougher it is: of four of those that were traced, each
// counts by how close its depth is
vec4 screenReflection(float roughness) {
  if (frame.reflections.id == 0u || roughness >= frame.reflectionRoughest)
    return vec4(0.0);
  const ivec2 last = textureSize(sampler2DOf(frame.reflections), 0) - 1;
  const vec2 at = gl_FragCoord.xy * frame.pixel * vec2(last + 1) - 0.5;
  const vec2 corner = floor(at + 1e-3), part = clamp(at - corner, 0.0, 1.0);
  const ivec2 base = ivec2(corner);
  const float rough = clamp(roughness / frame.reflectionRoughest, 0.0, 1.0);
  const int stride = rough > 0.35 ? 2 : 1;
  const vec2 across = mix(vec2(1.0 - part.x, part.x), vec2(0.5), rough * 0.85);
  const vec2 up = mix(vec2(1.0 - part.y, part.y), vec2(0.5), rough * 0.85);
  const float depth = 1.0 / gl_FragCoord.w, tolerance = 0.04 * depth + 0.04;
  vec4 sum = vec4(0.0); // the colors by how sure they are, and how sure
  float weights = 0.0;
#define TAP(x, y)                                                                                                      \
  {                                                                                                                    \
    const ivec2 tap = clamp(base + ivec2(x, y) * stride, ivec2(0), last);                                              \
    const vec4 found = texelFetch(sampler2DOf(frame.reflections), tap, 0);                                             \
    const float apart = (texelFetch(sampler2DOf(frame.reflectionDepths), tap, 0).r - depth) / tolerance;               \
    const float weight = across[x] * up[y] / (1.0 + apart * apart);                                                    \
    sum += vec4(found.rgb * found.a, found.a) * weight;                                                                \
    weights += weight;                                                                                                 \
  }
  TAP(0, 0) TAP(1, 0) TAP(0, 1) TAP(1, 1)
#undef TAP
  if (sum.a <= 1e-5 || weights <= 1e-5)
    return vec4(0.0);
  return vec4(sum.rgb / sum.a, clamp(sum.a / weights, 0.0, 1.0));
}

// Lights per pixel: blue (1) through green and yellow to red (16 or more), gray where there is none
vec3 heatOf(uint lights) {
  const float t = 4.0 * clamp(float(lights) / 16.0, 0.0, 1.0);
  return lights == 0u ? vec3(0.15) : clamp(1.5 - abs(t - vec3(3.0, 2.0, 1.0)), 0.0, 1.0);
}

// `specular`: the part of it that is reflected
vec3 lit(Look look, vec3 toEye, out vec3 specular) {
  const vec3 albedo = toLinear(frame.gammaCorrect, look.color);
  specular = vec3(0.0);
#if !defined(TERRAIN) && !defined(IMPOSTOR) // the ground has no material (a null address), an impostor is always lit
  if ((draw.material.data.flags & UNLIT) != 0u)
    return look.emission + albedo;
#endif
#ifdef TRANSPARENT
  const Surfel s = surfelOf(look, albedo, toEye, look.occlusion);
#else
  const Surfel s = surfelOf(look, albedo, toEye, look.occlusion * screenOcclusion());
#endif

#if defined(TERRAIN) || defined(IMPOSTOR)
  const Lightmap map = noLightmap();
#else
  const Lightmap map = readLightmap(draw.instances.at[vInstance].lightmap.w, vLightmapUv);
#endif
  const uvec2 cluster = clusterAt(gl_FragCoord.xy, 1.0 / gl_FragCoord.w);
  vec3 light = ambientLight(frame.ambient, s);
  for (int i = 0; i < frame.directionalCount; ++i)
    light += directionalLight(frame.directionalLights.at[i], s, map, i == 0); // the first one is the sun
  readonly IndexList around = frame.clusterLamps;
  LampList lamps = frame.lamps;
  for (uint k = cluster.x; k < cluster.x + cluster.y; ++k)
    light += lampLight(around.at[k], lamps, s, map);
  if (frame.plainAmbient > 0.0)
    light = mix(light, ambientLight(vec3(0.7), s), frame.plainAmbient);

  vec4 reflection = vec4(0.0);
#ifdef TRANSPARENT
  if (frame.opaqueColor.id != 0u && (draw.material.data.flags & NO_SCREEN_REFLECTIONS) == 0u)
    reflection = traceReflection(look.at, look.normal, look.roughness);
#elif defined(MIRROR)
  reflection = frame.opaqueColor.id != 0u ? traceReflection(look.at, look.normal, look.roughness)
                                          : screenReflection(look.roughness);
#elif !defined(DECAL)
  reflection = screenReflection(look.roughness);
#endif
#if defined(TERRAIN)
  const uint probes = 0xffffffffu;
#else
  const uint probes = draw.instances.at[vInstance].probes;
#endif
  light += environmentLight(s, probes, map, reflection, specular);
  if (frame.showLightCounts == 1)
    return mix((look.emission + light) * 0.4, heatOf(cluster.y), 0.6);
  return look.emission + light;
}
#endif

#ifdef CUT_OUT
// Whether the pixel is one that a model fading into its impostor, or the impostor, leaves to the other: both take them
// in the same order (interleaved gradient noise)
bool ditheredOut() {
  if (draw.dither == 0.0)
    return false;
  const vec2 pixel = floor(gl_FragCoord.xy) + float(frame.ditherFrame) * 5.588238;
  const float order = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
  return draw.dither > 0.0 ? order >= draw.dither : order < -draw.dither;
}
#endif

void main() {
  Look look = readLook();
  const vec3 toEye = normalize(frame.eye - look.at);
  const float seen = throughFog(frame.fog, length(frame.eye - look.at));

#ifdef DECAL
  // Gone by the top and the bottom of its box, so where it goes over an edge it does not end in a line
  look.color *= vDecalColor.rgb;
  look.alpha *= vDecalColor.a * clamp((0.5 - abs(vDecalHeight)) * 6.0, 0.0, 1.0);
#ifdef MULTIPLY
  outColor = vec4(mix(vec3(1.0), toLinear(frame.gammaCorrect, look.color), look.alpha * seen), 1.0);
  return;
#else
  if (look.alpha < 0.004) { // nothing to light
    outColor = vec4(0.0);
    return;
  }
#endif
#endif

#ifdef CUSTOM_SURFACE
  float coverage = customLook(look, toEye, draw.coverage == 1);
#else
  float coverage = 1.0;
#endif
#if !defined(TRANSPARENT) && !defined(IMPOSTOR_CAPTURE)
#if defined(TERRAIN) || defined(IMPOSTOR) || defined(DECAL)
  makeWet(look);
#else
  if ((draw.material.data.flags & UNLIT) == 0u) // which has its own color, whatever is around
    makeWet(look);
#endif
#endif
#ifdef CUT_OUT
  // Leaves and twigs thinner than a texel of an impostor's pictures are a coverage under any cutoff: sharpened like the
  // rest, they would be gone
#ifdef IMPOSTOR
  const bool thin = (draw.material.data.flags & SOLID) == 0u;
#else
  const bool thin = false;
#endif
  if (thin && draw.coverage == 1)
    coverage = min(coverage, clamp(look.alpha, 0.0, 1.0));
  else if (draw.coverage == 1)
    coverage = min(coverage, clamp((look.alpha - draw.alphaCutoff) / max(fwidth(look.alpha), 1e-4) + 0.5, 0.0, 1.0));
  else if (look.alpha < (thin ? 0.4 : draw.alphaCutoff))
    coverage = 0.0;
  if (ditheredOut())
    coverage = 0.0;
  // What covers no sample is not worth lighting. One discard, that asks only that: with two of them, KosmicKrisp without
  // MSAA writes the depth of what the second leaves out, and with another condition here, 2x MSAA covers edges otherwise.
  if (coverage <= 0.0)
    discard;
  look.alpha = 1.0;
#endif

#ifdef PREPASS
#if defined(TERRAIN) || defined(IMPOSTOR)
  const bool unlit = false;
#else
  const bool unlit = (draw.material.data.flags & UNLIT) != 0u;
#endif
  outSurface = vec4(encodeOctahedral(mat3(frame.view) * look.normal), unlit ? 2.0 : look.roughness, coverage);
#elif defined(IMPOSTOR_CAPTURE)
  const CaptureData capture = Capture(draw.extra).data;
  outColor = vec4(look.color, 1.0);
  outSurface = vec4(look.normal * 0.5 + 0.5, dot(capture.depth, vec4(look.at, 1.0)));
  outMaterial = vec4(look.roughness, look.metallic, look.occlusion, 1.0);
  outEmission = vec4(look.emission * capture.emission, 1.0);
#else
  vec3 specular;
  vec3 color = max(mix(frame.fog.color, lit(look, toEye, specular), seen), 0.0);
  if (draw.tint != 0u) { // darker where it turns away, so its shape is seen in any light
    const vec3 tint = toLinear(frame.gammaCorrect, unpackUnorm4x8(draw.tint).rgb);
    color = mix(min(color, vec3(1.0)) * 0.4, tint * (0.25 + 0.75 * abs(dot(look.normal, toEye))), 0.7);
    specular = vec3(0.0);
    look.alpha = max(look.alpha, 0.5); // clear glass has a color to see too
  }
  float alpha = (draw.coverage == 1 ? coverage : look.alpha) * draw.opacity;
#ifdef TRANSPARENT
#ifdef CUSTOM_REFRACTS
  const bool refracts = true; // it is not blended, so it shows what is behind it even where it bends nothing
#else
  const bool refracts = look.refraction > 0.0;
#endif
  // Where it is shallow its body goes, and its reflections only at the very edge
  const float soft = draw.material.data.softEdge;
  float body = 1.0, rim = 1.0;
  if (soft > 0.0 && frame.opaqueDepth.id != 0u) {
    const float deep = depthUnder(look.at, look.flatNormal);
    body = smoothstep(0.0, soft, deep);
    rim = smoothstep(0.0, soft * 0.25, deep);
  }
  if (frame.opaqueColor.id != 0u && refracts) {
    // The reflections stay whole and the rest covers what is behind as the blend would have: the surface's own color is
    // its alpha's share, so the background is not tinted again (tinting it by the albedo turned dark water opaque)
    body *= clamp(alpha, 0.0, 1.0);
    color = max(color - specular, 0.0) * body + refracted(look.normal, look.refraction) * (1.0 - body) +
            max(specular, 0.0) * rim;
    alpha = 1.0;
  } else if (body < 1.0) {
    // Blended: what is reflected is whole by the time the alpha, less than its, took its share
    color = max(color - specular, 0.0) + max(specular, 0.0) * (rim / max(body, 1e-3));
    alpha *= body;
  }
#endif
  outColor = vec4(color, alpha);
#endif
}
