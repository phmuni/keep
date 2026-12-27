#version 460
// The depth of the ground where it has holes: nothing there

#include "textures.glsl"
#include "frame.glsl"
#include "draw.glsl"
#include "terrain.glsl"

layout(location = 2) in vec2 vUv;

void main() {
  if (isHoleAt(vUv))
    discard;
}
