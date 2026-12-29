#pragma once
// The assets of a project converted ahead for its players: models and textures as the caches keep them (see "Prepared
// assets" in foundation/fileCache.h). The launcher's Export runs it, with the engine's Lua runner:
//
//   runner --prepare <project folder> <output folder>

#include <string>

struct PreparedAssets {
  int models = 0, textures = 0; // how many files were read
  bool ok = false;              // false: there is no such project
};

// Reads the models in the project's assets/, and the textures that its scenes, prefabs and materials name, each as it
// is used there. What is only named in a script is left for the player's computer. Needs neither a window nor a GPU.
PreparedAssets prepareAssets(const std::string &projectFolder, const std::string &outputFolder);
