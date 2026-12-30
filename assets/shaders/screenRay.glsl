// Reflections found on the screen: a ray is marched through the depth of the opaque scene

struct ScreenHit {
  bool found;
  vec2 place;   // on the screen
  vec3 at;      // in the camera's space
  float travel; // from the ray's start
  float facing; // 1, down to 0 for a ray that comes back to the camera, which sees nothing of what it meets
};

struct ScreenRay {
  Texture depth;
  mat4 projection;
  float near;
  float reach;
  float thickness; // how far behind a surface the ray may be and still have met it
  int steps; // to go the height of the screen, and at most
  float jitter; // where in its step it looks, 0 to 1
};

// Where in the camera's space what is seen at a place of the screen is, `away` from the camera
vec3 seenAt(mat4 projection, vec2 place, float away) {
  const vec2 ndc = place * 2.0 - 1.0 + vec2(projection[2][0], projection[2][1]);
  return vec3(ndc / vec2(projection[0][0], projection[1][1]), -1.0) * away;
}

ScreenHit marchScreen(ScreenRay ray, vec3 origin, vec3 normal) {
  ScreenHit hit = ScreenHit(false, vec2(0.0), vec3(0.0), 0.0, 0.0);
  const vec3 r = normalize(reflect(normalize(origin), normal));
  hit.facing = clamp(1.0 - max(r.z, 0.0) * 2.0, 0.0, 1.0);
  // Off the surface a little, not to meet it on the first step
  const vec3 start = origin + normal * (0.02 + 0.002 * abs(origin.z));
  const float far = r.z > 1e-5 ? min(ray.reach, max((-ray.near - start.z) / r.z, 0.0)) : ray.reach;
  if (hit.facing <= 0.0 || far <= 1e-3)
    return hit;

  // On the screen, where the depth and 1 / w are straight along the ray: nothing is divided while marching
  const vec3 end = start + r * far;
  const vec4 clip0 = ray.projection * vec4(start, 1.0), clip1 = ray.projection * vec4(end, 1.0);
  const float k0 = 1.0 / max(clip0.w, 1e-5), k1 = 1.0 / max(clip1.w, 1e-5);
  const vec3 p0 = vec3(clip0.xy * k0 * 0.5 + 0.5, clip0.z * k0);
  const vec3 along = vec3(clip1.xy * k1 * 0.5 + 0.5, clip1.z * k1) - p0;
  float last = 1.0; // where it leaves the screen
  if (abs(along.x) > 1e-6)
    last = min(last, ((along.x > 0.0 ? 1.0 : 0.0) - p0.x) / along.x);
  if (abs(along.y) > 1e-6)
    last = min(last, ((along.y > 0.0 ? 1.0 : 0.0) - p0.y) / along.y);
  if (last <= 1e-5)
    return hit;

#define DEPTH_AT(uv) textureLod(sampler2DOf(ray.depth), uv, 0.0).r
  const vec2 info = vec2(ray.projection[2][2], ray.projection[3][2]);
  // Steps of the same length on the screen, short enough not to jump over a thin post: a short ray takes few
  const vec2 size = vec2(textureSize(sampler2DOf(ray.depth), 0));
  const float across = length(along.xy * last * vec2(size.x / size.y, 1.0)); // in heights of the screen
  const int steps = clamp(int(ceil(across * float(ray.steps))), 8, max(ray.steps, 8));
  const float part = last / float(steps);
  float before = 0.0, now = part * (0.25 + 0.75 * ray.jitter);
  bool wasBehind = false;
  // As it went behind what it is behind: how far from the camera it was, and what is seen there, beside that near thing.
  // Only the same seen past its other edge goes on behind it, as a wall does: another thing there may not. `hiding`: how
  // far the near thing is where it was last looked at, as its own surface may lead away from the camera too.
  float entered = 0.0, beside = -1.0, hiding = 0.0;
#define GOES_ON(stored)                                                                                                \
  (viewDepth(info, stored) > max(entered, hiding + ray.thickness) &&                                                   \
   abs(viewDepth(info, stored) - beside) < max(ray.thickness, beside * 0.1))
  for (int i = 0; i < steps && now <= last; ++i) {
    const vec3 p = p0 + along * now;
    const float stored = DEPTH_AT(p.xy);
    const bool behind = stored < 1.0 && p.z > stored;
    if (behind && !wasBehind) {
      // It went behind something in this step: where, halving five times
      float low = before, high = now;
      for (int k = 0; k < 5; ++k) {
        const float middle = 0.5 * (low + high), there = DEPTH_AT(p0.xy + along.xy * middle);
        if (there < 1.0 && p0.z + along.z * middle > there)
          high = middle;
        else
          low = middle;
      }
      const vec3 found = p0 + along * high;
      const float there = DEPTH_AT(found.xy);
      const float past = viewDepth(info, found.z) - viewDepth(info, there);
      // Within what is left of the step the ray itself goes this far away: at a distance more than any thickness
      const float slack = abs(viewDepth(info, found.z) - viewDepth(info, p0.z + along.z * low));
      if (there < 1.0 && past >= -0.02 - slack && past < ray.thickness + slack) {
        hit.found = true;
        hit.place = found.xy;
        hit.at = mix(start * k0, end * k1, high) / max(mix(k0, k1, high), 1e-6);
        hit.travel = length(hit.at - start);
        return hit;
      }
      entered = viewDepth(info, p0.z + along.z * low);
      const float open = DEPTH_AT(p0.xy + along.xy * low);
      hiding = viewDepth(info, there);
      beside = open < 1.0 ? viewDepth(info, open) : -1.0; // the sky: nothing goes on
    } else if (behind && GOES_ON(stored)) {
      // Out from behind something near, and already behind what is farther: it met that where the near thing hides it.
      // A place seen of it close by stands for it, or the near thing would leave its outline in the reflection. Not
      // the closest: the picture has the near thing's color along its edge.
      // From the very edge, or each ray would take the color of where its steps happen to fall.
      float low = before, edge = now;
      for (int k = 0; k < 5; ++k) {
        const float middle = 0.5 * (low + edge);
        if (GOES_ON(DEPTH_AT(p0.xy + along.xy * middle)))
          edge = middle;
        else
          low = middle;
      }
      const float beyond = edge + part;
      const float high = beyond <= last && GOES_ON(DEPTH_AT(p0.xy + along.xy * beyond)) ? beyond : now;
      vec2 seen = p0.xy + along.xy * high;
      const vec2 aside = normalize(vec2(-along.y * size.y, along.x * size.x) + vec2(1e-6, 0.0)) * 3.0 / size;
      if (!GOES_ON(DEPTH_AT(seen + aside)))
        seen -= aside;
      else if (!GOES_ON(DEPTH_AT(seen - aside)))
        seen += aside;
      hit.found = true;
      hit.place = seen;
      hit.at = seenAt(ray.projection, seen, viewDepth(info, DEPTH_AT(seen)));
      hit.travel = length(hit.at - start);
      return hit;
    }
    if (behind && wasBehind)
      hiding = viewDepth(info, stored);
    wasBehind = behind;
    before = now;
    now += part;
  }
  if (!wasBehind || beside < 0.0)
    return hit;

  // It ends hidden. By what is near: what it met there may show past the edge, a little farther the same way
  const vec3 ending = p0 + along * last;
  const vec2 onward = along.xy / max(length(along.xy * vec2(size.x / size.y, 1.0)), 1e-6) / float(ray.steps);
  const float ended = viewDepth(info, ending.z);
  for (int i = 1; i <= ray.steps / 4; ++i) {
    const vec2 place = ending.xy + onward * float(i);
    if (any(lessThan(place, vec2(0.0))) || any(greaterThan(place, vec2(1.0))))
      break;
    const float there = DEPTH_AT(place);
    const float away = viewDepth(info, there);
    if (there >= 1.0)
      break; // the sky
    if (!GOES_ON(there)) {
      hiding = away;
      continue;
    }
    if (away >= ended)
      break; // it did not get that far
    // Not at the very edge, where the picture still has the near thing's color
    const float beyond = DEPTH_AT(place + onward);
    const bool further = beyond < 1.0 && GOES_ON(beyond);
    hit.found = true;
    hit.place = further ? place + onward : place;
    hit.at = seenAt(ray.projection, hit.place, further ? viewDepth(info, beyond) : away);
    hit.travel = length(hit.at - start);
    return hit;
  }
#undef GOES_ON
#undef DEPTH_AT
  return hit;
}

// How sure a reflection is, from 0 to 1: less toward the screen's edges, far along the ray and for rough surfaces.
// `place`: where on the screen its color was read
float reflectionSureness(ScreenHit hit, vec2 place, float reach, float roughness, float roughest) {
  const vec2 edge = min(place, 1.0 - place);
  return smoothstep(0.0, 0.1, min(edge.x, edge.y)) * hit.facing * (1.0 - smoothstep(reach * 0.75, reach, hit.travel)) *
         (1.0 - smoothstep(roughest * 0.6, roughest, roughness));
}
