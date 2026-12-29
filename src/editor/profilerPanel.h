#pragma once
// The editor's Profiler panel, in two tabs. Time: a graph of the last frames' CPU and GPU times and a table of the
// stages of the frame. Memory: what takes the graphics card's memory, by what it is for and by file. Both can be
// frozen.

#include "foundation/profiler.h"
#include "rendering/videoMemory.h"
#include <vector>

class Engine;

class ProfilerPanel {
public:
  void draw(Engine &engine, float uiScale);
  // Not drawn this frame: what it had of the memory is old when it is back
  void hidden() {
    m_wasOpen = false;
    m_memoryAt = -1.0;
  }
  double memoryReadAt() const { return m_memoryAt; } // for the tests: below 0 when the Memory tab has nothing read

private:
  void drawTime(float uiScale);
  void drawMemory(Engine &engine, float uiScale);

  bool m_frozen = false;
  bool m_wasOpen = false;           // last frame, to bring the panel forward when it opens
  int m_focusFrames = 0;            // frames left of bringing it forward
  std::vector<ProfileEntry> m_rows; // what it shows: the live profile, or the frozen copy
  std::vector<ProfileFrame> m_frames;
  VideoMemory m_memory;
  double m_memoryAt = -1.0; // when m_memory was read, in ImGui's time; below 0: not since the tab was shown
};
