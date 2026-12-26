// How bright the scene's light is shown

#include "textures.glsl"

// What exposure.comp keeps from frame to frame: two texels, the stops the picture is used to and what comes of them.
// Without one (`metered` is none), it is `fixedExposure`. For the scene's colors, which without the gamma-correct
// lighting are display values.
float exposureOf(Texture metered, float fixedExposure, int gammaCorrect) {
  const float exposure = metered.id != 0u ? texelFetch(sampler2DOf(metered), ivec2(1, 0), 0).r : fixedExposure;
  return gammaCorrect == 1 ? exposure : pow(exposure, 1.0 / 2.2);
}
