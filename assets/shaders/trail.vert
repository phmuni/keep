#version 460
// The ribbon of a Trail (see TrailSystem), drawn where particles are: after tone mapping, over the scene. Like them it
// fades out with the fog.

#include "textures.glsl"
#include "frame.glsl"

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vAcross; // across, blur

struct TrailVertex {
  vec3 position;
  vec4 color;
  float across; // 0 at the edge's start, 1 at its tip; past them where it is blurred
  float blur;   // how far, as a share of the edge
};
layout(buffer_reference, scalar) readonly buffer TrailVertices { TrailVertex at[]; };

layout(push_constant, scalar) uniform Push {
  Frame pass;
  TrailVertices vertices;
} push;
#define frame push.pass.data

void main() {
  const TrailVertex vertex = push.vertices.at[gl_VertexIndex];
  const float fade = throughFog(frame.fog, length(vertex.position - frame.eye)) *
                     throughAir(frame.air, frame.eye, vertex.position);
  vColor = vec4(vertex.color.rgb, vertex.color.a * fade);
  vAcross = vec2(vertex.across, vertex.blur);
  gl_Position = frame.viewProjection * vec4(vertex.position, 1.0);
}
