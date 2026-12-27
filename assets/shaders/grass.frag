#version 460
// Grass lit at its corners

// Within the blade, even where it covers only the corner of a pixel: beyond its ends the color would go below zero
layout(location = 0) centroid in vec3 vColor;
layout(location = 0) out vec4 outColor;

void main() { outColor = vec4(vColor, 1.0); }
