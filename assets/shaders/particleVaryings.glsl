// What particle.vert passes to particle.frag when each particle has a picture (PICTURES). VARYING is `out` in one and
// `in` in the other.

layout(location = 2) flat VARYING uint vTexture;   // none: a soft disc
layout(location = 3) flat VARYING vec4 vFrame;     // where its frame begins in the texture, and how large it is there
layout(location = 4) flat VARYING vec3 vRead;      // the level to read, and how near the frame's edges (0 to 1 across it)
layout(location = 5) flat VARYING float vCovers;   // 1 it covers what is behind it, 0 it adds to it
layout(location = 6) flat VARYING float vDepth;    // how far in front of the camera
layout(location = 7) flat VARYING float vSoftness; // over how far it fades out to what is behind it
layout(location = 8) VARYING vec3 vLight;          // in the scene: what its color is times, linear
layout(location = 9) flat VARYING float vFogged;   // and how much of the fog's color it has
layout(location = 10) flat VARYING float vBlurred; // out of focus: how far from its edges it is whole, 0 to 1
