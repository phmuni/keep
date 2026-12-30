// The model's surface along the pixel's ray, from the three pictures

const float VIEWS = float(IMPOSTOR_VIEWS);

// Whether a picture that has nothing (or less) where the ray meets it can be missing a point the others show: it is
// behind what the picture sees, or right at the edge of it, as the top of a crate is in one taken level with it. Seen
// against nothing, the point is not there. Only of a solid model: a crown of leaves has gaps, which this would fill.
float maybeHidden(int view, vec3 point) {
  const vec3 axis = vViews[view].xyz;
  const int number = int(vViews[view].w + 0.5);
  const vec2 cell = vec2(number % IMPOSTOR_VIEWS, number / IMPOSTOR_VIEWS);
  const vec3 side = normalize(vec3(axis.z, 0.0, -axis.x)), up = cross(axis, side);
  const vec3 reach = vec3(dot(box.extent, abs(side)), dot(box.extent, abs(up)), dot(box.extent, abs(axis)));
  const vec2 at = clamp(vec2(dot(point, side), dot(point, up)) / reach.xy, vec2(-1.1), vec2(1.1));
  const vec2 uv = (cell + 0.5 + at * (0.5 - IMPOSTOR_PADDING)) / VIEWS;
  const float covered = textureLod(draw.material.data.diffuse, uv, 1.0).a;
  if (covered < 0.02)
    return 0.0;
  const float nearest = (textureLod(draw.material.data.normal, uv, 1.0).a / covered * 2.0 - 1.0) * reach.z;
  const float inFront = (dot(point, axis) - nearest) / reach.z;
  return smoothstep(0.35, 0.5, covered) * (1.0 - smoothstep(0.1, 0.2, inFront));
}

Look readLook() {
  const MaterialData material = draw.material.data;
  const vec3 ray = normalize(vRay);
  vec4 color = vec4(0.0);
  vec3 emitted = vec3(0.0), normals = vec3(0.0);
  float distances = 0.0, found[3] = float[3](0.0, 0.0, 0.0);
  for (int i = 0; i < 3; ++i) {
    if (vWeights[i] <= 0.0)
      continue;
    const vec3 axis = vViews[i].xyz;
    const int number = int(vViews[i].w + 0.5);
    const vec2 cell = vec2(number % IMPOSTOR_VIEWS, number / IMPOSTOR_VIEWS);
    const vec3 side = normalize(vec3(axis.z, 0.0, -axis.x)), up = cross(axis, side);
    const vec3 reach = vec3(dot(box.extent, abs(side)), dot(box.extent, abs(up)), dot(box.extent, abs(axis)));
    const float start = dot(vEye, axis), along = min(dot(ray, axis), -0.05);

    // Where the ray meets the plane through the model's middle, then, with the depth found there, the surface. From the
    // blurred pictures to the sharp ones, so a part away from the middle is found from the empty space the ray first
    // meets.
    float travel = -start / along;
    vec3 point = vEye + ray * travel;
    vec2 at = vec2(dot(point, side), dot(point, up)) / reach.xy;
    const vec2 scale = vec2((0.5 - IMPOSTOR_PADDING) / VIEWS), middle = (cell + 0.5) / VIEWS;
    const vec2 dx = dFdx(at) * scale, dy = dFdy(at) * scale;
    // One look is enough for a model a few pixels across
    const bool once = max(length(dx), length(dy)) * VIEWS > 0.03;
    // Each look goes to the depth it finds, or, from the second on, to where the last two say they would agree: along a
    // face the ray hardly dips into, the depths alone get there too slowly.
    float before = travel, gapBefore = 0.0;
    for (int tries = 0; tries < (once ? 1 : 3); ++tries) {
      const int blur = once ? 1 : max(3 - tries, 1);
      const vec2 uv = middle + clamp(at, vec2(-1.1), vec2(1.1)) * scale;
      const float covered = textureLod(material.diffuse, uv, float(blur)).a;
      const float depth = textureLod(material.normal, uv, float(blur)).a;
      if (covered < 0.02)
        continue;
      const float next = ((depth / covered * 2.0 - 1.0) * reach.z - start) / along;
      const float gap = next - travel, change = gap - gapBefore; // 0 where the ray meets the surface
      const float secant = travel - gap * (travel - before) / change;
      const bool agree =
          tries > 0 && change * (travel - before) < 0.0 && abs(secant - travel) < 2.0 * max(reach.x, reach.z);
      before = travel;
      gapBefore = gap;
      travel = agree ? secant : next;
      point = vEye + ray * travel;
      at = vec2(dot(point, side), dot(point, up)) / reach.xy;
    }
    const vec2 uv = middle + clamp(at, vec2(-1.1), vec2(1.1)) * scale;
    const vec4 texel = textureGrad(material.diffuse, uv, dx, dy);
    color += texel * vWeights[i];
    found[i] = texel.a;
    normals += (textureGrad(material.normal, uv, dx, dy).rgb * 2.0 - texel.a) * vWeights[i];
    emitted += textureGrad(material.emissionMap, uv, dx, dy).rgb * vWeights[i];
    distances += travel * texel.a * vWeights[i];
  }

  const Instance instance = draw.instances.at[vInstance];
  const float covered = max(color.a, 1e-3);
  float alpha = color.a;
  if ((material.flags & SOLID) != 0u && color.a > 0.02 && color.a < 0.98) {
    const vec3 point = vEye + ray * (distances / covered);
    for (int i = 0; i < 3; ++i)
      if (vWeights[i] > 0.0 && found[i] < 0.98)
        alpha += vWeights[i] * (1.0 - found[i]) * maybeHidden(i, point);
  }
  Look look;
  look.at = (instance.model * vec4(box.center + vEye + ray * (distances / covered), 1.0)).xyz;
  look.flatNormal = normalize(instance.normal * (length(normals) > 1e-4 ? normals : vec3(0.0, 1.0, 0.0)));
  look.normal = look.flatNormal;
  look.uv = vec2(0.0);
  look.color = color.rgb / covered;
  look.alpha = alpha;
  look.metallic = material.metallic;
  look.roughness = material.roughness;
  look.occlusion = material.occlusionStrength;
  look.refraction = 0.0;
  look.emission = emitted / covered * material.emission;
  return look;
}
