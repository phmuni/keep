// See screenEffects.h.

#include "engine/screenEffects.h"

#include <algorithm>
#include <cmath>

void ScreenEffects::set(const std::string &name, const ColorGrading &effect, float seconds) {
  const ColorGrading wanted = effect.clamped();
  const bool atOnce = !std::isfinite(seconds) || seconds <= 0.0f;
  if (atOnce && wanted == ColorGrading()) {
    m_effects.erase(name);
    return;
  }
  if (!atOnce && wanted == this->wanted(name))
    return;
  Effect &one = m_effects[name];
  one.wanted = wanted;
  one.before = one.shown;
  one.length = atOnce ? 0.0f : seconds;
  one.elapsed = 0.0f;
  one.advance(0.0f);
}

ColorGrading ScreenEffects::wanted(const std::string &name) const {
  const auto found = m_effects.find(name);
  return found != m_effects.end() ? found->second.wanted : ColorGrading();
}

void ScreenEffects::Effect::advance(float seconds) {
  elapsed += std::max(seconds, 0.0f);
  shown = elapsed < length ? mix(before, wanted, elapsed / length) : wanted;
}

void ScreenEffects::advance(float seconds) {
  for (auto it = m_effects.begin(); it != m_effects.end();) {
    it->second.advance(seconds);
    it =
        it->second.shown == ColorGrading() && it->second.wanted == ColorGrading() ? m_effects.erase(it) : std::next(it);
  }
}

ColorGrading ScreenEffects::shown() const {
  ColorGrading all;
  glm::vec3 color(0.0f); // of the vignettes: each as much as its strength, so none is over another
  float strength = 0.0f;
  for (const auto &[name, effect] : m_effects) {
    all = layered(all, effect.shown);
    color += effect.shown.vignetteColor * effect.shown.vignette;
    strength += effect.shown.vignette;
  }
  if (strength > 0.0f)
    all.vignetteColor = color / strength;
  return all;
}
