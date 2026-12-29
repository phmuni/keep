// What takes the graphics card's memory, sorted by what it is for: textures, models, shadows, baked light...
//
// Things are told apart by the names their textures and buffers were created with (gpu::createTexture, createBuffer).
// Those of files are "image: <path>" and "mesh: <path>", so each file is an item; a new kind of thing needs its name in
// the list of videoMemory.cpp, or it is under "Other".
#pragma once

#include "gpu/gpu.h"
#include <cstdint>
#include <string>
#include <vector>

struct VideoMemoryItem {
  std::string name; // a file's path, or what it is ("sun shadows")
  int count = 0;    // textures and buffers
  uint64_t bytes = 0;
};

struct VideoMemoryGroup {
  std::string name;
  int count = 0;
  uint64_t bytes = 0;
  std::vector<VideoMemoryItem> items; // the largest first
};

struct VideoMemory {
  // By the whole program, as the driver counts it: the groups, `reserved`, and what the driver keeps for itself (the
  // window's pictures, shaders). Where the driver does not tell, what the engine asked it for.
  uint64_t used = 0;
  uint64_t budget = 0;   // how much the program can use before it slows down or runs out; changes with other programs
  uint64_t reserved = 0; // asked of the driver ahead of need, with nothing in it yet
  uint64_t outside = 0;  // in the computer's own memory, where the graphics card has one of its own
  std::vector<VideoMemoryGroup> groups; // the largest first
};

VideoMemory sortVideoMemory(const gpu::MemoryUse &use);
