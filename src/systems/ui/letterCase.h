#pragma once
// Capitals for RCSS's text-transform. RmlUi has them for a to z only, and "Gráficos" would come out as "GRáFICOS": the
// build gives its ElementText.cpp this instead (CMakeLists.txt). It goes through a text byte by byte, so this does too.
// Nothing but the standard library here: it is compiled into RmlUi.

#include <string>

namespace letterCase {

// The other case of a letter, or the letter itself: Latin with its accents, Greek and Cyrillic
inline unsigned other(unsigned c, bool upper) {
  const auto shifted = [&](unsigned firstUpper, unsigned lastUpper, unsigned by) {
    const unsigned first = upper ? firstUpper + by : firstUpper, last = upper ? lastUpper + by : lastUpper;
    return c >= first && c <= last ? (upper ? c - by : c + by) : 0u;
  };
  const auto inPairs = [&](unsigned firstUpper,
                           unsigned lastLower) { // a capital, its small letter, the next capital...
    if (c < firstUpper || c > lastLower)
      return 0u;
    const bool isUpper = (c - firstUpper) % 2 == 0;
    return isUpper == upper ? c : upper ? c - 1 : c + 1;
  };
  if (c == 0xD7 || c == 0xF7 || c == 0x130 || c == 0x131) // the signs among the letters; Turkish has its own rules
    return c;
  if (c == (upper ? 0xFFu : 0x178u))
    return upper ? 0x178 : 0xFF;
  if (upper && c == 0x3C2) // the sigma at the end of a word
    return 0x3A3;
  const unsigned found[] = {shifted('A', 'Z', 0x20),     shifted(0xC0, 0xDE, 0x20),   inPairs(0x100, 0x137),
                            inPairs(0x139, 0x148),       inPairs(0x14A, 0x177),       inPairs(0x179, 0x17E),
                            inPairs(0x1A0, 0x1A5),       inPairs(0x1AF, 0x1B0),       inPairs(0x218, 0x21B),
                            shifted(0x386, 0x386, 0x26), shifted(0x388, 0x38A, 0x25), shifted(0x38C, 0x38C, 0x40),
                            shifted(0x38E, 0x38F, 0x3F), shifted(0x391, 0x3AB, 0x20), shifted(0x400, 0x40F, 0x50),
                            shifted(0x410, 0x42F, 0x20), inPairs(0x460, 0x481),       inPairs(0x48A, 0x4BF),
                            inPairs(0x4D0, 0x52F),       inPairs(0x1E00, 0x1E95),     inPairs(0x1EA0, 0x1EFF)};
  for (const unsigned one : found)
    if (one)
      return one;
  return c;
}

// The next byte of a text in UTF-8, after those in `before`: with the last byte of a letter, the letter has the other
// case. Its first bytes, already in `before`, change with it.
inline void change(std::string &before, char &byte, bool upper) {
  const unsigned last = static_cast<unsigned char>(byte);
  if (last < 0x80) {
    byte = static_cast<char>(other(last, upper));
    return;
  }
  const size_t size = before.size();
  if (last >= 0xC0 || size == 0)
    return; // the first byte of a letter
  const unsigned previous = static_cast<unsigned char>(before[size - 1]);
  if (previous >= 0xC2 && previous <= 0xDF) {
    const unsigned c = other((previous & 0x1F) << 6 | (last & 0x3F), upper);
    before[size - 1] = static_cast<char>(0xC0 | c >> 6);
    byte = static_cast<char>(0x80 | (c & 0x3F));
  } else if (size > 1 && static_cast<unsigned char>(before[size - 2]) == 0xE1 && previous >= 0xB8 && previous <= 0xBB) {
    const unsigned c = other(0x1000 | (previous & 0x3F) << 6 | (last & 0x3F), upper); // Vietnamese and others
    before[size - 1] = static_cast<char>(0x80 | (c >> 6 & 0x3F));
    byte = static_cast<char>(0x80 | (c & 0x3F));
  }
}

} // namespace letterCase
