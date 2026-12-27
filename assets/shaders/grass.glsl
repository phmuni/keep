// Grass (see grassRenderer.h): GrassData of shaderTypes.h

// GrassTuft of components/grassData.h
struct Tuft {
  uvec2 place;  // x | y << 16, z | height << 16
  uint color;   // rgb, 8 bits each; how far its blades stand from its middle
  uint ground;  // the normal's x and z, 8 bits each; the seed, 16
};
layout(buffer_reference, scalar) readonly buffer Tufts { Tuft at[]; };
layout(buffer_reference, scalar) readonly buffer Pushers { vec4 at[]; }; // feet and radius

struct GrassData {
  Tufts tufts;
  Pushers pushers;
  vec3 corner;    // of the cell, in the world
  float cell;     // how far it goes each way
  float tallest;  // what a height of 1 is
  float widest;   // what a spread of 1 is
  float count;    // of tufts in all of the cell, of which the first are drawn
  float width;    // of a blade
  int steps;      // of a blade
  int pushing;    // how many pushers
  vec2 evensOut;  // the distances where a blade starts to lose the bend of every other step, and has lost it
  float fullTo;   // the distance up to which all the tufts are there
  float range;    // where the last ones end
  float density;  // how much of them the player has
  vec2 wind;      // across the ground, as long as it is strong
};
layout(buffer_reference, scalar) readonly buffer Grass { GrassData data; };
#define grass Grass(draw.extra).data
