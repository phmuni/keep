#version 460

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vAcross;
layout(location = 0) out vec4 outColor;

void main() {
  // Strongest near the tip, thin toward the start, and no hard line at either side; out of focus both sides are as soft
  // as it is blurred, and it is as much light over a wider ribbon
  const float across = vAcross.x, blur = vAcross.y;
  const float shape = mix(0.2, 1.0, clamp(across, 0.0, 1.0)) * smoothstep(-blur, 0.15 + blur, across) *
                      (1.0 - smoothstep(0.9 - blur, 1.0 + blur, across)) * inversesqrt(1.0 + blur * blur);
  outColor = vec4(vColor.rgb, vColor.a * shape);
}
