// The names of the graphics settings' choices: see graphicsSettings.h.

#include "rendering/graphicsSettings.h"

#include <cctype>
#include <string>

namespace {
std::string lowerCase(std::string_view name) {
  std::string lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  return lower;
}
} // namespace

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
  const std::string lower = lowerCase(name);
  for (const ShadowQuality quality : {ShadowQuality::Low, ShadowQuality::Medium, ShadowQuality::High})
    if (lower == shadowQualityName(quality))
      return quality;
  return std::nullopt;
}

const char *impostorFadeName(ImpostorFade fade) {
  switch (fade) {
  case ImpostorFade::Alpha:
    return "alpha";
  case ImpostorFade::None:
    return "none";
  default:
    return "dither";
  }
}

std::optional<ImpostorFade> impostorFadeFromName(std::string_view name) {
  const std::string lower = lowerCase(name);
  for (const ImpostorFade fade : {ImpostorFade::Dither, ImpostorFade::Alpha, ImpostorFade::None})
    if (lower == impostorFadeName(fade))
      return fade;
  return std::nullopt;
}
