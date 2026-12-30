// What transparent surfaces see of the opaque picture behind them: reflections (see ssr.h) and refraction. Mirrors
// trace their reflections here too, in the last frame's picture.

#include "depth.glsl"
#include "screenRay.glsl"

float depthBehind(vec2 uv) { return textureLod(sampler2DOf(frame.opaqueDepth), uv, 0.0).r; }

vec3 colorBehind(vec2 uv) {
  const vec3 color = clamp(textureLod(sampler2DOf(frame.opaqueColor), uv, 0.0).rgb, vec3(0.0), vec3(64.0));
  return any(isnan(color)) ? vec3(0.0) : color;
}

// rgb what the surface reflects of the screen, a how sure that is
vec4 traceReflection(vec3 at, vec3 normal, float roughness) {
  if (frame.reflectionIntensity <= 0.0 || roughness >= frame.reflectionRoughest)
    return vec4(0.0);
  const ScreenRay ray = ScreenRay(frame.opaqueDepth, frame.projection, frame.near, frame.reflectionReach,
                                  frame.reflectionThickness, frame.reflectionSteps, 0.5);
  ScreenHit hit = marchScreen(ray, (frame.view * vec4(at, 1.0)).xyz, normalize(mat3(frame.view) * normal));
  if (!hit.found)
    return vec4(0.0);
  if (frame.reflectsLastFrame == 1) {
    // The depth is smaller than the picture: beside something nearer the color may be that thing's, so a little away
    const vec2 texel = 1.5 / vec2(textureSize(sampler2DOf(frame.opaqueDepth), 0));
    const vec2 info = vec2(frame.projection[2][2], frame.projection[3][2]);
    const vec2 sides[4] = vec2[](vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
    vec2 aside = vec2(0.0);
    for (int i = 0; i < 4; ++i) {
      const float beside = textureLod(sampler2DOf(frame.opaqueDepth), hit.place + sides[i] * texel, 0.0).r;
      if (viewDepth(info, beside) < -hit.at.z - max(frame.reflectionThickness, -hit.at.z * 0.05))
        aside -= sides[i] * texel;
    }
    const vec4 clip = frame.viewToPreviousClip * vec4(hit.at, 1.0);
    if (clip.w <= 1e-5)
      return vec4(0.0);
    hit.place = clamp(clip.xy / clip.w * 0.5 + 0.5 + aside, vec2(0.0), vec2(1.0));
  }
  const float sure = reflectionSureness(hit, hit.place, frame.reflectionReach, roughness, frame.reflectionRoughest);
  return vec4(colorBehind(hit.place), clamp(sure * frame.reflectionIntensity, 0.0, 1.0));
}

// How deep, across the surface, what is under it is around the pixel, but for what stands before it
float depthUnder(vec3 at, vec3 normal) {
  const vec4 behind = textureGather(sampler2DOf(frame.opaqueDepth), gl_FragCoord.xy * frame.pixel);
  const vec2 info = vec2(frame.projection[2][2], frame.projection[3][2]);
  float farther = 0.0, count = 0.0; // by how much of the way from the eye
  for (int i = 0; i < 4; ++i) {
    const float more = behind[i] < 1.0 ? viewDepth(info, behind[i]) * gl_FragCoord.w - 1.0 : 1e3;
    if (more > 0.0) {
      farther += more;
      count += 1.0;
    }
  }
  return abs(dot(at - frame.eye, normal)) * farther / max(count, 1.0);
}

// What is behind the surface, moved by how it bends the light: more the farther behind it is
vec3 refracted(vec3 normal, float strength) {
  const vec2 here = gl_FragCoord.xy * frame.pixel;
  const float behind = depthBehind(here);
  const vec2 info = vec2(frame.projection[2][2], frame.projection[3][2]);
  const float gap = behind < 1.0 ? max(viewDepth(info, behind) - 1.0 / gl_FragCoord.w, 0.0) : 4.0;
  const vec2 bend = (mat3(frame.view) * normal).xy * (strength * 0.12 * clamp(gap * 0.25, 0.08, 1.0));
  const vec2 there = clamp(here + bend, vec2(0.001), vec2(0.999));
  return colorBehind(depthBehind(there) < gl_FragCoord.z ? here : there); // not what is in front of the surface
}
