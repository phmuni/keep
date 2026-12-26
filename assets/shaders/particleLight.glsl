// The light on a particle, worked out for its corners: smoke has no surface, so it takes light from every side, more
// from the one `facing` is turned to, and has no highlights

#include "lighting.glsl"
#include "environment.glsl"

vec3 lightAround(vec3 at, vec3 facing, uint probes) {
  vec3 light = vec3(0.0), unused = vec3(0.0);
  float total = 0.0;
  if (probes != 0xffffffffu)
    for (int k = 0; k < 4; ++k) {
      const uint i = (probes >> (k * 8)) & 255u;
      if (i == 255u)
        break;
      const float weight = insideBox(at, frame.probes.at[i].low, frame.probes.at[i].high, frame.probes.at[i].blend);
      if (weight > 0.0)
        light += probeIrradiance(i, facing) * weight * frame.probes.at[i].intensity;
      total += weight;
    }
  light /= max(total, 1.0);
  const float sky = 1.0 - min(total, 1.0);
  for (int i = 0; i < 2; ++i)
    addSky(i, sky * (i == 0 ? 1.0 - frame.skyBlend : frame.skyBlend), facing, facing, 0.0, true, light, unused);
  if (frame.lightVolumeCount > 0) {
    const vec4 baked = probesLight(at, facing);
    light = light * (1.0 - baked.a) + baked.rgb;
  }
  return light;
}

float lightSide(vec3 facing, vec3 toLight) { return (0.5 + 0.5 * dot(facing, toLight)) / PI; }

// `across`: where it is in the view, 0 to 1 each way as the clusters go; `depth`: how far in front of the camera
vec3 particleLight(vec3 at, vec3 facing, vec2 across, float depth, uint probes) {
  const Lightmap none = noLightmap();
  vec3 light = frame.ambient + lightAround(at, facing, probes);
  for (int i = 0; i < frame.directionalCount; ++i) {
    const LightData sun = frame.directionalLights.at[i];
    float reach;
    const float shadow = i == 0 ? sunShadow(at, vec3(0.0), reach) : 0.0; // the first one is the sun
    light += sun.radiance * lightSide(facing, sun.toLight) * (1.0 - shadow);
  }
  const uvec2 cluster = clusterAt(clamp(across, 0.0, 1.0) * vec2(CLUSTER_GRID_X, CLUSTER_GRID_Y) / frame.clusterTiles,
                                  depth);
  for (uint k = cluster.x; k < cluster.x + cluster.y; ++k) {
    const uint lamp = frame.clusterLamps.at[k];
    const LampData data = frame.lamps.at[lamp & LAMP_NUMBER];
    const vec3 ray = data.place.xyz - at;
    const float square = dot(ray, ray), ratio2 = square * data.place.w * data.place.w;
    if (ratio2 >= 1.0)
      continue;
    const float dist = sqrt(max(square, 1e-12));
    const float left = float(lampLeft(lamp, ray / dist, half(ratio2)));
    if (left <= 0.0)
      continue;
    float shadow = 0.0;
    if ((lamp & LAMP_HAS_SHADOW) != 0u)
      shadow = pointShadow(frame.lampDetails.at[lamp & LAMP_NUMBER], at, vec3(0.0), dist, none);
    light += data.radiance.rgb * left * lightSide(facing, ray / dist) * (1.0 - shadow);
  }
  return mix(light, vec3(0.7), frame.plainAmbient);
}
