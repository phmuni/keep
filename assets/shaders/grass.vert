#version 460
// A blade of a tuft of grass, from its number: two vertices at each step up and one at the tip, already lit

#define FEW_SHADOW_TAPS
#include "textures.glsl"
#include "numbers.glsl"
#include "frame.glsl"
#include "draw.glsl"
#include "grass.glsl"
#include "particleLight.glsl"

layout(location = 0) centroid out vec3 vColor;

float hash(float n) { return fract(sin(n) * 43758.5453); }

void main() {
  GrassData g = grass;
  const Tuft tuft = g.tufts.at[gl_InstanceIndex];
  const int perBlade = g.steps * 2 + 1;
  const int blade = gl_VertexIndex / perBlade, corner = gl_VertexIndex % perBlade;
  const int stepUp = corner / 2;
  const float up = float(stepUp) / float(g.steps); // 0 at the root, 1 at the tip
  const float side = corner == perBlade - 1 ? 0.0 : (corner & 1) == 0 ? -1.0 : 1.0;

  const vec3 inCell = vec3(tuft.place.x & 0xffffu, tuft.place.x >> 16, tuft.place.y & 0xffffu) / 65535.0;
  const vec3 middle = g.corner + inCell * g.cell;
  const vec2 slope = vec2(tuft.ground & 0xffu, (tuft.ground >> 8) & 0xffu) / 127.5 - 1.0;
  const vec3 normal = vec3(slope.x, sqrt(max(1.0 - dot(slope, slope), 0.04)), slope.y);
  const float seed = float(tuft.ground >> 16) / 65536.0 * 61.0 + float(blade) * 7.31;

  // Fewer tufts the farther away, each wider to cover as much. The ones that go sink first, and at the range all do.
  const float far = distance(frame.eye, middle);
  const float kept = clamp((g.range - far) / (g.range - g.fullTo), 0.0, 1.0);
  const float share = max(kept * kept * g.density, 1e-5);
  const float grown = clamp((1.15 - (float(gl_InstanceIndex) + 0.5) / g.count / share) / 0.15, 0.0, 1.0) *
                      smoothstep(0.0, 0.3, kept);

  const float turn = hash(seed) * 6.2832, around = hash(seed + 3.1) * 6.2832;
  const float away = sqrt(hash(seed + 1.7)) * float(tuft.color >> 24) / 255.0 * g.widest;
  vec3 root = middle + vec3(cos(around) * away, 0.0, sin(around) * away);
  root.y -= dot(slope, root.xz - middle.xz) / normal.y;

  float height = float(tuft.place.y >> 16) / 65535.0 * g.tallest * (0.65 + 0.5 * hash(seed + 5.3)) * grown;
  const vec3 across = vec3(cos(turn), 0.0, sin(turn)), front = vec3(-across.z, 0.0, across.x);
  const float width = g.width * grown / (max(kept, 0.2) * sqrt(sqrt(g.density)));

  // Gusts that go over the field, and each blade's own shiver
  const float strength = length(g.wind);
  const float along = strength > 0.0 ? dot(root.xz, g.wind / strength) : 0.0;
  const float gust = 0.5 + 0.5 * sin(along * 0.35 - frame.time * 1.7 + sin(root.x * 0.13 + root.z * 0.17) * 2.0);
  const float shiver = sin(frame.time * 5.0 + seed * 4.0) * 0.15;
  vec2 lean = front.xz * (0.25 + 0.35 * hash(seed + 9.2)) + g.wind * (gust + shiver);

  // Away from who walks there, and down
  for (int i = 0; i < g.pushing; ++i) {
    const vec4 pusher = g.pushers.at[i];
    const vec2 from = root.xz - pusher.xz;
    const float apart = length(from);
    // Not from a floor below, nor from feet that are over it
    const float over = pusher.y - root.y;
    const float pushed = (1.0 - smoothstep(pusher.w * 0.5, pusher.w + 0.45, apart)) *
                         (1.0 - smoothstep(0.3, 1.0, over / max(height, 0.05))) * smoothstep(-1.2, -0.6, over);
    lean += (apart > 1e-3 ? from / apart : front.xz) * pushed * 1.3;
    height *= 1.0 - 0.45 * pushed;
  }

  // However strong the wind, no farther than 1.3 of its height: as far as GrassData takes a cell to reach
  const float leaning = length(lean);
  if (leaning > 0.8)
    lean *= (0.8 + 0.5 * (1.0 - exp((0.8 - leaning) * 2.0))) / leaning;

  // The middle of the blade at `t` of the way up: the more it leans, the lower its tip
  const vec3 upward = normalize(vec3(0.0, 1.0, 0.0) + normal * 0.3);
  const float drop = dot(lean, lean) / (1.0 + 0.8 * dot(lean, lean)) * 0.45;
#define MIDDLE(t) ((upward * (t) + vec3(lean.x, -drop, lean.y) * (t) * (t)) * height)
  vec3 bent = MIDDLE(up);
  if ((stepUp & 1) == 1 && g.steps > 1) { // a step that the next distance does not have goes to where it will not show
    const float one = 1.0 / float(g.steps);
    bent = mix(bent, (MIDDLE(up - one) + MIDDLE(up + one)) * 0.5, smoothstep(g.evensOut.x, g.evensOut.y, far));
  }
  const vec3 at = root + bent + across * side * width * (1.0 - up);
  gl_Position = frame.viewProjection * vec4(at, 1.0);

  // Blades narrower than a pixel would glitter as the view moves: what makes each unlike the next goes with the distance
  const float own = 1.0 - smoothstep(6.0, 35.0, far) * 0.85;
  // The ground's normal more than the blade's, so that a field is lit as one thing
  const vec3 facing =
      normalize(normal + (front * (dot(front, frame.eye - at) > 0.0 ? 0.35 : -0.35) + across * side * 0.3) * own);
  const vec3 light = particleLight(at + normal * 0.03, facing, gl_Position.xy / gl_Position.w * 0.5 + 0.5,
                                   gl_Position.w, 0xffffffffu);
  const vec3 base = vec3(tuft.color & 0xffu, (tuft.color >> 8) & 0xffu, (tuft.color >> 16) & 0xffu) / 255.0 *
                    (1.0 + (0.4 * hash(seed + 11.0) - 0.2) * own);
  const vec3 color = toLinear(frame.gammaCorrect, base) * mix(0.9, mix(0.5, 1.15, up), own) * light;
  vColor = mix(frame.fog.color, color, throughFog(frame.fog, distance(frame.eye, at)));
}
