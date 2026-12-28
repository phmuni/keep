// From the scene's light to what a display shows

// The highlight roll-off of Khronos PBR Neutral: colors below startCompression pass unchanged, so scenes keep their
// look, and brighter light compresses smoothly (keeping its hue) instead of clipping to flat white. Its toe, which
// darkens the shadows of brightly exposed scenes, is left out: this engine's scenes are mostly dim.
vec3 neutralTonemap(vec3 color) {
  const float startCompression = 0.8 - 0.04;
  const float desaturation = 0.15;
  const float peak = max(color.r, max(color.g, color.b));
  if (peak < startCompression)
    return color;
  const float d = 1.0 - startCompression;
  const float newPeak = 1.0 - d * d / (peak + d - startCompression);
  const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
  return mix(color * (newPeak / peak), vec3(newPeak), g);
}

// With gamma-correct lighting the scene is linear: its highlights are compressed into range, then it is encoded.
// Without it, the scene already is display values, and only gets clamped.
vec3 displayed(int gammaCorrect, vec3 color) {
  if (gammaCorrect == 1)
    color = pow(neutralTonemap(max(color, vec3(0.0))), vec3(1.0 / 2.2));
  return clamp(color, 0.0, 1.0);
}

// What a scene or an area does to the colors of the finished picture (ColorGrading, ready to use). The passes that may
// come last have a variant that does it, GRADED: no other scene pays for it.
struct Grading {
  float saturation;
  float contrast;
  vec3 balance; // the temperature and the tint
  vec3 shadows;
  vec3 midtones;
  vec3 highlights;
  float vignette;
  vec3 vignetteColor;
  float gamma; // of the player's brightness, over all of it
};

#ifdef GRADED
// To display values, from the light they stand for (linear, 0 to 1): the caller has that, or decodes the picture once.
// `uv` is where on the screen, for the vignette.
vec3 graded(Grading grading, vec3 light, vec2 uv) {
  const vec3 kLight = vec3(0.2126, 0.7152, 0.0722);
  light *= grading.balance;
  light = max(mix(vec3(dot(light, kLight)), light, grading.saturation), vec3(0.0));
  vec3 color = max((pow(light, vec3(1.0 / 2.2)) - 0.46) * grading.contrast + 0.46, vec3(0.0)); // (0.46: middle gray)
  const float brightness = clamp(dot(color, kLight), 0.0, 1.0);
  const float dark = 1.0 - smoothstep(0.0, 0.5, brightness), bright = smoothstep(0.5, 1.0, brightness);
  color *= grading.shadows * dark + grading.midtones * (1.0 - dark - bright) + grading.highlights * bright;
  color = clamp(color, 0.0, 1.0);
  // Nothing around the middle, half of it in the middle of the edges, all of it in the corners; oval, as the screen is
  const vec2 off = uv * 2.0 - 1.0;
  color = mix(color, grading.vignetteColor, grading.vignette * smoothstep(0.1, 1.9, dot(off, off)));
  return grading.gamma == 1.0 ? color : pow(color, vec3(grading.gamma));
}
#endif

// The bloom is linear light: added in linear space, then encoded again
vec3 withBloom(int gammaCorrect, vec3 color, vec3 bloom) {
  return clamp(gammaCorrect == 1 ? pow(pow(color, vec3(2.2)) + bloom, vec3(1.0 / 2.2)) : color + bloom, 0.0, 1.0);
}
