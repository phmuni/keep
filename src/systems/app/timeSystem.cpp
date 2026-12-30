// Time system implementation: how long each frame took, and the time scale and pause applied to it.

#include "systems/app/timeSystem.h"
#include <SDL3/SDL_timer.h>
#include <algorithm>

namespace {
constexpr float kMaxDeltaTime = 0.25f, kSettlingDeltaTime = 1.0f / 60.0f;
} // namespace

void TimeSystem::begin() {
  m_lastFrameNs = SDL_GetTicksNS();
  m_deltaTime = 0.0f;
}

void TimeSystem::update() { update(SDL_GetTicksNS()); }

void TimeSystem::update(uint64_t nowNs) {
  // Whole nanoseconds until the difference is taken: seconds in a float lose the milliseconds after a few hours
  const float passed =
      nowNs > m_lastFrameNs ? static_cast<float>(static_cast<double>(nowNs - m_lastFrameNs) / 1e9) : 0.0f;
  // A long stall (loading, a debugger, the window held still) is not game time: capped, so nothing jumps afterwards
  m_unscaledDeltaTime =
      m_fixedStep > 0.0f ? m_fixedStep : std::min(passed, m_settling > 0 ? kSettlingDeltaTime : kMaxDeltaTime);
  m_settling = std::max(m_settling - 1, 0);
  m_deltaTime = m_paused ? 0.0f : m_unscaledDeltaTime * m_timeScale;
  m_lastFrameNs = nowNs;
}

float TimeSystem::getDeltaTime() const { return m_deltaTime; }

float TimeSystem::getUnscaledDeltaTime() const { return m_unscaledDeltaTime; }

void TimeSystem::setFrameLimit(int framesPerSecond) {
  m_frameLimit = framesPerSecond >= 20 && framesPerSecond <= 1000 ? framesPerSecond : 0;
  m_nextFrameNs = 0;
}

void TimeSystem::setDisplayRate(float perSecond) {
  m_displayPeriodNs =
      perSecond >= 20.0f && perSecond <= 1000.0f ? static_cast<uint64_t>(1e9 / static_cast<double>(perSecond)) : 0;
}

uint64_t TimeSystem::frameWait(uint64_t nowNs) {
  const uint64_t limit = m_frameLimit > 0 ? 1'000'000'000ull / static_cast<uint64_t>(m_frameLimit) : 0;
  const uint64_t period = std::max(limit, m_displayPeriodNs);
  if (period == 0)
    return 0;
  if (nowNs > m_nextFrameNs + period || m_nextFrameNs > nowNs + 2 * period)
    m_nextFrameNs = nowNs; // the first one, or after a stall
  const uint64_t wait = m_nextFrameNs > nowNs ? m_nextFrameNs - nowNs : 0;
  m_nextFrameNs += period;
  return wait;
}
