#pragma once
// How the light of a scene becomes a picture: its exposure and its color grading. A scene keeps both in its Skybox, and
// an area may have its own, which come in as the player enters it (AreaEnvironment).

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/vec3.hpp>

// How bright the scene's light is shown. It is told in stops: 1 more is twice as bright, 1 less half.
// Automatic, it follows what is seen as eyes do: a dark cave slowly brightens, and coming out of it the day dazzles for
// a moment. Trails, and particles that are neither `lit` nor `glow`, are not affected: their colors are the screen's.
struct Exposure {
  bool automatic = false;
  float compensation = 0.0f; // stops added always, automatic or not
  float minimum = -2.0f;     // automatic: the most it darkens a bright place, in stops...
  float maximum = 2.0f;      // ...and brightens a dark one: the lower, the darker the dark stays
  float toBright = 3.0f;     // how fast it gets used to more light, per second (about 1/toBright seconds)...
  float toDark = 1.0f;       // ...and to less, which takes eyes longer

  // The same with every value within what can be shown
  Exposure clamped() const;
  friend bool operator==(const Exposure &a, const Exposure &b) {
    return a.automatic == b.automatic && a.compensation == b.compensation && a.minimum == b.minimum &&
           a.maximum == b.maximum && a.toBright == b.toBright && a.toDark == b.toDark;
  }
  friend bool operator!=(const Exposure &a, const Exposure &b) { return !(a == b); }
};

// The colors of the finished picture: the scene, its bloom and its particles, not the game's UI
struct ColorGrading {
  float saturation = 1.0f;  // 0 is black and white
  float contrast = 1.0f;    // around the middle gray
  float temperature = 0.0f; // -1 cold (blue) to 1 warm (orange)
  float tint = 0.0f;        // -1 green to 1 magenta
  glm::vec3 shadows{1.0f};  // what the dark, the middle and the bright parts are multiplied by
  glm::vec3 midtones{1.0f};
  glm::vec3 highlights{1.0f};
  float vignette = 0.0f;         // the corners, and what is near them, go to `vignetteColor`: 1 all the way
  glm::vec3 vignetteColor{0.0f}; // as the screen shows it

  // The same with every value within what can be shown
  ColorGrading clamped() const;
  friend bool operator==(const ColorGrading &a, const ColorGrading &b) {
    return a.saturation == b.saturation && a.contrast == b.contrast && a.temperature == b.temperature &&
           a.tint == b.tint && a.shadows == b.shadows && a.midtones == b.midtones && a.highlights == b.highlights &&
           a.vignette == b.vignette && a.vignetteColor == b.vignetteColor;
  }
  friend bool operator!=(const ColorGrading &a, const ColorGrading &b) { return !(a == b); }
};

inline Exposure Exposure::clamped() const {
  const auto within = [](float value, float low, float high, float otherwise) {
    return std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
  };
  const Exposure defaults;
  Exposure result = *this;
  result.compensation = within(compensation, -10.0f, 10.0f, defaults.compensation);
  result.minimum = within(minimum, -10.0f, 10.0f, defaults.minimum);
  result.maximum = std::max(within(maximum, -10.0f, 10.0f, defaults.maximum), result.minimum);
  result.toBright = within(toBright, 0.0f, 1000.0f, defaults.toBright);
  result.toDark = within(toDark, 0.0f, 1000.0f, defaults.toDark);
  return result;
}

inline ColorGrading ColorGrading::clamped() const {
  const auto within = [](float value, float low, float high, float otherwise) {
    return std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
  };
  ColorGrading result = *this;
  result.saturation = within(saturation, 0.0f, 4.0f, 1.0f);
  result.contrast = within(contrast, 0.0f, 4.0f, 1.0f);
  result.temperature = within(temperature, -1.0f, 1.0f, 0.0f);
  result.tint = within(tint, -1.0f, 1.0f, 0.0f);
  for (int i = 0; i < 3; ++i) {
    result.shadows[i] = within(shadows[i], 0.0f, 4.0f, 1.0f);
    result.midtones[i] = within(midtones[i], 0.0f, 4.0f, 1.0f);
    result.highlights[i] = within(highlights[i], 0.0f, 4.0f, 1.0f);
    result.vignetteColor[i] = within(vignetteColor[i], 0.0f, 1.0f, 0.0f);
  }
  result.vignette = within(vignette, 0.0f, 1.0f, 0.0f);
  return result;
}

// From `a` (0) to `b` (1)
inline ColorGrading mix(const ColorGrading &a, const ColorGrading &b, float share) {
  // The color of the one that shows: nothing goes through black because the other side has no vignette
  const float ofA = a.vignette * (1.0f - share), ofB = b.vignette * share;
  const glm::vec3 vignetteColor = ofA + ofB > 0.0f ? (a.vignetteColor * ofA + b.vignetteColor * ofB) / (ofA + ofB)
                                                   : glm::mix(a.vignetteColor, b.vignetteColor, share);
  return {glm::mix(a.saturation, b.saturation, share),
          glm::mix(a.contrast, b.contrast, share),
          glm::mix(a.temperature, b.temperature, share),
          glm::mix(a.tint, b.tint, share),
          glm::mix(a.shadows, b.shadows, share),
          glm::mix(a.midtones, b.midtones, share),
          glm::mix(a.highlights, b.highlights, share),
          ofA + ofB,
          vignetteColor};
}

// `over` done to a picture that already has `under`: neither takes the place of the other. Of several, only the whole
// is to be kept within what can be shown (clamped()): one may take back what another added.
inline ColorGrading layered(const ColorGrading &under, const ColorGrading &over) {
  ColorGrading result;
  result.saturation = under.saturation * over.saturation;
  result.contrast = under.contrast * over.contrast;
  result.temperature = under.temperature + over.temperature;
  result.tint = under.tint + over.tint;
  result.shadows = under.shadows * over.shadows;
  result.midtones = under.midtones * over.midtones;
  result.highlights = under.highlights * over.highlights;
  const float left = under.vignette * (1.0f - over.vignette); // of the one beneath, seen through the other
  result.vignette = left + over.vignette;
  result.vignetteColor = result.vignette > 0.0f
                             ? (under.vignetteColor * left + over.vignetteColor * over.vignette) / result.vignette
                             : under.vignetteColor;
  return result;
}

// An exposure between two, of which only one may be automatic: `automatic` is how much of the automatic one shows
struct BlendedExposure {
  Exposure settings;
  float automatic = 0.0f;

  BlendedExposure() = default;
  BlendedExposure(const Exposure &exposure) // NOLINT(google-explicit-constructor)
      : settings(exposure.clamped()), automatic(exposure.automatic ? 1.0f : 0.0f) {}
};
inline BlendedExposure mix(const BlendedExposure &a, const BlendedExposure &b, float share) {
  // What only the automatic one uses is that of the side that is automatic
  const float limits = a.automatic + b.automatic > 0.0f
                           ? share * b.automatic / std::max((1.0f - share) * a.automatic + share * b.automatic, 1e-6f)
                           : share;
  BlendedExposure result;
  result.automatic = glm::mix(a.automatic, b.automatic, share);
  result.settings.automatic = result.automatic > 0.0f;
  result.settings.compensation = glm::mix(a.settings.compensation, b.settings.compensation, share);
  result.settings.minimum = glm::mix(a.settings.minimum, b.settings.minimum, limits);
  result.settings.maximum = glm::mix(a.settings.maximum, b.settings.maximum, limits);
  result.settings.toBright = glm::mix(a.settings.toBright, b.settings.toBright, limits);
  result.settings.toDark = glm::mix(a.settings.toDark, b.settings.toDark, limits);
  return result;
}
