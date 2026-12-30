#pragma once
// Frame timing: delta time and elapsed time tracking.

#include "foundation/ecs/systemManager.h"
#include <cstdint>

class TimeSystem : public BaseSystem {
private:
  float m_deltaTime = 0.0f;         // scaled by the time scale, 0 while paused
  float m_unscaledDeltaTime = 0.0f; // real time between frames
  float m_timeScale = 1.0f;
  bool m_paused = false;
  uint64_t m_lastFrameNs = 0;
  int m_frameLimit = 0;
  uint64_t m_displayPeriodNs = 0; // of the display that the frames are to keep the pace of, 0: none
  uint64_t m_nextFrameNs = 0;     // when the frame limit lets the next one start
  int m_settling = 0;             // for how many more frames the time that passes is kept short
  float m_fixedStep = 0.0f;       // when set, every frame lasts exactly this long, whatever the clock says

public:
  TimeSystem() = default;
  ~TimeSystem() = default;

  void begin();
  void update();
  // The same at a given time of the clock, in nanoseconds
  void update(uint64_t nowNs);

  // The frames that come take long for what is made in them (a scene that has just opened): each counts for a sixtieth
  // of a second at most, so that nothing leaps in them
  void settle(int frames) { m_settling = frames; }

  // Simulation time (particles, game logic)
  float getDeltaTime() const;
  // Real time (camera, UI, timers that should keep running while paused)
  float getUnscaledDeltaTime() const;

  float getTimeScale() const { return m_timeScale; }
  void setTimeScale(float scale) { m_timeScale = scale > 0.0f ? scale : 0.0f; } // NaN too: it would poison every step
  bool isPaused() const { return m_paused; }
  void setPaused(bool paused) { m_paused = paused; }

  // The most frames in a second, 20 to 1000; 0, or any other number, for no limit
  void setFrameLimit(int framesPerSecond);
  int frameLimit() const { return m_frameLimit; }
  // With vsync: how many times a second the display shows a picture, 0 for not known. Frames then start no closer
  // together than that. Left to run ahead they fill the driver's queue and stand still until it has emptied: as many
  // are shown, but the time each one took, which all that moves goes by, is uneven.
  void setDisplayRate(float perSecond);
  // How long a frame that would start now has to wait, in nanoseconds, to keep to the limit and to the display. Asked
  // once a frame. The pace is even: a frame a little late does not make the ones after it late, and a stall is not
  // caught up on.
  uint64_t frameWait(uint64_t nowNs);

  // Repeatable runs: each frame advances time by `seconds` (0 goes back to real time)
  void setFixedStep(float seconds) { m_fixedStep = seconds; }
};
