// The names of the graphics settings' choices: see graphicsSettings.h.

#include "rendering/graphicsSettings.h"

#include <cctype>
#include <string>

const char *shadowQualityName(ShadowQuality quality) {
  switch (quality) {
  case ShadowQuality::Low:
    return "low";
  case ShadowQuality::High:
    return "high";
  default:
    return "medium";
  }
}

std::optional<ShadowQuality> shadowQualityFromName(std::string_view name) {
  std::string lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  for (const ShadowQuality quality : {ShadowQuality::Low, ShadowQuality::Medium, ShadowQuality::High})
    if (lower == shadowQualityName(quality))
      return quality;
  return std::nullopt;
}
