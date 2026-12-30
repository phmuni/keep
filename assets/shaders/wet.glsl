// Wet surfaces: darker, as water fills what is porous, and smoother

float wetNoise(vec2 at) {
  const vec2 cell = floor(at), part = at - cell, s = part * part * (3.0 - 2.0 * part);
#define WET_RANDOM(offset) fract(sin(dot(cell + offset, vec2(127.1, 311.7))) * 43758.5453)
  return mix(mix(WET_RANDOM(vec2(0, 0)), WET_RANDOM(vec2(1, 0)), s.x),
             mix(WET_RANDOM(vec2(0, 1)), WET_RANDOM(vec2(1, 1)), s.x), s.y);
#undef WET_RANDOM
}

// How wet a place of the world is, 0 to 1: as the wettest of those it is in
float wetnessAt(vec3 at) {
  if (frame.wetSquare <= 0.0)
    return 0.0;
  const ivec2 square = ivec2(floor((at.xz - frame.wetCorner) / frame.wetSquare));
  if (any(lessThan(square, ivec2(0))) || any(greaterThan(square, ivec2(63))))
    return 0.0;
  const uint found = frame.wetSquares.at[square.y * 64 + square.x];
  if (found == 0xffffffffu)
    return 0.0;
  // It does not dry along a perfect curve
  const float uneven = (wetNoise(at.xz * 3.0) + 0.5 * wetNoise(at.xz * 11.0) - 0.75) * 0.5;
  float wet = 0.0;
  for (int i = 0; i < 4; ++i) {
    const uint which = found >> (i * 8) & 255u;
    if (which == 255u)
      break;
    const WetAreaData area = frame.wetAreas.at[which];
    const vec4 p = vec4(at, 1.0);
    const float away = length(vec3(dot(area.toBall[0], p), dot(area.toBall[1], p), dot(area.toBall[2], p)));
    if (away < 1.0)
      wet = max(wet, area.amount * clamp((1.0 - away) / max(area.softness, 1e-3) + uneven * area.softness *
                                             min((1.0 - away) * 8.0, 1.0), 0.0, 1.0));
  }
  return wet * wet * (3.0 - 2.0 * wet);
}

void makeWet(inout Look look) {
  const float wet = wetnessAt(look.at);
  if (wet <= 0.0)
    return;
  const float porous = clamp((look.roughness - 0.3) * 2.0, 0.0, 1.0) * (1.0 - look.metallic);
  look.color *= 1.0 - 0.4 * wet * porous; // (as authored: about a third of the light)
  look.roughness *= 1.0 - 0.7 * wet;
}
