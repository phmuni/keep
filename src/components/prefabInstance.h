#pragma once
// Links an instance of a prefab to its file, so editing the file updates the instances (see SceneSerializer, "Linked
// prefab instances"). PrefabInstance sits on the instance's root; PrefabPart on every entity that came from the file
// (the root too), holding its number in the file ("part"), which is how the structure is matched again later.
// Entities added to an instance afterwards have no PrefabPart: updates leave them alone.
//
// A part belongs to the nearest instance of its `owner` above it. That is not always the nearest instance there is: a
// prefab can add inside another prefab nested in it (a house that hangs a wreath on its door).
//
// What the instance changed from the file (its overrides) is not stored here: it is the difference between the
// instance as it is and the file as it was when the instance last matched it, found when needed (saving a scene,
// Apply, an update). Only the path and the indices live in components, so they cost nothing per frame.

#include <string>

struct PrefabInstance {
  std::string path; // as scene files write paths: relative to the executable's folder ("../assets/prefabs/car.json")
};

struct PrefabPart {
  int index = 0;     // its number in the prefab file
  int outer = -1;    // a nested instance's root only: its number in the enclosing prefab (-1: it stands alone)
  std::string owner; // PrefabInstance::path of the instance it is a part of; empty: the nearest one above it
};
