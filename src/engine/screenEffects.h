#pragma once
// Screen effects by name, each coming in over its own time, and what all of them do to the picture together:
// GameGraphics::setScreenEffect, and the preview of a cutscene.

#include "foundation/pictureLook.h"
#include <map>
#include <string>

class ScreenEffects {
public:
  void set(const std::string &name, const ColorGrading &effect, float seconds);
  ColorGrading wanted(const std::string &name) const; // what was asked for; ColorGrading() if there is none
  void advance(float seconds);
  void clear() { m_effects.clear(); }
  ColorGrading shown() const; // all of them, as far as each is

private:
  struct Effect {
    ColorGrading wanted, before, shown;  // what was asked for, what was shown then, and what is now
    float length = 0.0f, elapsed = 0.0f; // of the change, in seconds
    void advance(float seconds);
  };
  std::map<std::string, Effect> m_effects; // by name
};
