#pragma once
// Where the beats and bars of a piece of music are, for what is to change in time with it.

#include <algorithm>
#include <cmath>
#include <cstdint>

// When something of the music happens: at once, or on the next beat or bar of the track that is heard. A track whose
// tempo nobody gave has none, and is not waited for.
enum class MusicAt { Now, Beat, Bar };

struct MusicBeat {
  float bpm = 0.0f;    // beats a minute; 0: not known
  int beats = 4;       // of a bar
  float offset = 0.0f; // seconds into the file where the first bar begins

  bool known() const { return std::isfinite(bpm) && bpm >= 1.0f && bpm <= 1000.0f; }
  double bar() const { return static_cast<double>(std::clamp(beats, 1, 64)); }
  double first() const {
    return std::isfinite(offset) ? std::clamp(static_cast<double>(offset), 0.0, 3600.0) : 0.0;
  } // seconds

  // The first frame from `cursor` on where a beat or a bar begins, at `rate` frames a second. `length`: of a file that
  // starts over at its end (0: it does not, or it is not known); a frame past it is one of the next time around.
  uint64_t next(uint64_t cursor, MusicAt at, double rate, uint64_t length) const {
    if (at == MusicAt::Now || !known())
      return cursor;
    const double unit = rate * 60.0 / static_cast<double>(bpm) * (at == MusicAt::Bar ? bar() : 1.0);
    const double begins = first() * rate, here = static_cast<double>(cursor);
    double count = std::max(std::floor((here - begins) / unit), 0.0);
    while (std::llround(begins + count * unit) < static_cast<long long>(cursor))
      count += 1.0;
    const auto frame = static_cast<uint64_t>(std::llround(begins + count * unit));
    return length > 0 && frame >= length ? length + static_cast<uint64_t>(std::llround(begins)) : frame;
  }
  // The start of the bar `cursor` is in (the start of the file before the first)
  uint64_t barStart(uint64_t cursor, double rate) const {
    if (!known())
      return cursor;
    const double unit = rate * 60.0 / static_cast<double>(bpm) * bar();
    // (a frame that was rounded down to is in its own bar)
    const double count = std::floor((static_cast<double>(cursor) + 0.5 - first() * rate) / unit);
    return count < 0.0 ? 0 : static_cast<uint64_t>(std::llround(first() * rate + count * unit));
  }
};
