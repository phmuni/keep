#pragma once
// The shaders of what a scene draws besides models with materials (those are ResourceSystem::surfaceShader's), each
// compiled when first asked for.

#include "rendering/resources/shader.h"
#include <array>
#include <cstdint>
#include <optional>

enum class SceneShader : uint8_t {
  Sky,
  Grid, // the editor's
  Terrain,
  TerrainPrepass,
  TerrainDepth,
  TerrainHoles, // the same three, for where it has holes
  TerrainPrepassHoles,
  TerrainDepthHoles,
  Grass,
  Decal,
  DecalMultiply,
  Impostor,
  ImpostorPrepass,
  ImpostorPictures, // what a model's impostor is painted from
  Count
};

// Of one of the terrain's, the one for where it has holes
inline SceneShader withHoles(SceneShader terrain) {
  return static_cast<SceneShader>(static_cast<int>(terrain) + static_cast<int>(SceneShader::TerrainHoles) -
                                  static_cast<int>(SceneShader::Terrain));
}

class SceneShaders {
public:
  const Shader &get(SceneShader which);
  bool isCompiled(SceneShader which) const { return m_shaders[static_cast<size_t>(which)].has_value(); }

private:
  std::array<std::optional<Shader>, static_cast<size_t>(SceneShader::Count)> m_shaders;
};
