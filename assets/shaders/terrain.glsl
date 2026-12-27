// The ground (see terrainRenderer.h): TerrainData of its .cpp

// Each: its corner, and how far it is to the next one, in samples
layout(buffer_reference, scalar) readonly buffer Squares { vec3 at[]; };

struct TerrainData {
  Squares squares;
  vec3 corner; // in the world; y where it is flat
  float spacing; // of its samples
  vec2 eye;
  float away;      // how far the eye is above or below all of it
  float reach;     // where the first level of detail begins to go
  float height;    // from the lowest it can be to the highest
  float samples;   // to a side
  float lastLevel; // of detail
  Texture heights;
  Texture weights; // how much there is of each layer
  Texture colors;
  Texture normals;
  Texture holes; // 1 at the samples no triangle may touch
  vec4 layers[4]; // color, roughness
  vec4 tiles;     // how many times each repeats in a world unit
};
layout(buffer_reference, scalar) readonly buffer Terrain { TerrainData data; };
#define terrain Terrain(draw.extra).data

#ifdef HOLES
// Whether the triangle of samples there is missing, as TerrainData::isHalfOpen has it: whatever the detail it is drawn at
bool isHoleAt(vec2 uv) {
  const vec2 place = uv * terrain.samples - 0.5;
  const ivec2 last = ivec2(terrain.samples) - 1, corner = clamp(ivec2(floor(place)), ivec2(0), last - 1);
  const vec2 within = place - vec2(corner);
  const ivec2 side = within.y >= within.x ? ivec2(0, 1) : ivec2(1, 0);
  return texelFetch(sampler2DOf(terrain.holes), corner, 0).r + texelFetch(sampler2DOf(terrain.holes), corner + 1, 0).r +
             texelFetch(sampler2DOf(terrain.holes), corner + side, 0).r > 0.5;
}
#endif
