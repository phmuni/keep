#include "editor/surfacePlacement.h"
#define GLM_ENABLE_EXPERIMENTAL
#include <algorithm>
#include <cmath>
#include <glm/gtx/quaternion.hpp>
#include <limits>

namespace surfacePlacement {

float supportDistance(const glm::vec3 &boundsMin, const glm::vec3 &boundsMax, const glm::vec3 &scale,
                      const glm::quat &rotation, const glm::vec3 &normal) {
  // The normal in the entity's own frame: the corners are scaled there, which is how the rotated box is built
  const glm::vec3 local = glm::inverse(rotation) * normal;
  float most = -std::numeric_limits<float>::max();
  for (int corner = 0; corner < 8; ++corner) {
    const glm::vec3 c((corner & 1 ? boundsMax.x : boundsMin.x) * scale.x,
                      (corner & 2 ? boundsMax.y : boundsMin.y) * scale.y,
                      (corner & 4 ? boundsMax.z : boundsMin.z) * scale.z);
    most = std::max(most, -glm::dot(local, c));
  }
  return most;
}

bool grabbedOrigin(const glm::vec3 &rayOrigin, const glm::vec3 &rayDirection, const glm::vec3 &hitPoint,
                   const glm::vec3 &hitNormal, float height, const glm::vec3 &grab, glm::vec3 &origin) {
  const float facing = glm::dot(rayDirection, hitNormal);
  if (std::abs(facing) < 0.05f)
    return false;
  const float grabHeight = height + glm::dot(grab, hitNormal);
  const float along = glm::dot(hitPoint + hitNormal * grabHeight - rayOrigin, hitNormal) / facing;
  if (along <= 0.0f)
    return false;
  origin = rayOrigin + rayDirection * along - grab;
  return true;
}

bool heldOrigin(const glm::vec3 &rayOrigin, const glm::vec3 &rayDirection, const glm::vec3 &hitPoint,
                const glm::vec3 &hitNormal, float height, glm::vec3 &origin) {
  return grabbedOrigin(rayOrigin, rayDirection, hitPoint, hitNormal, height, glm::vec3(0.0f), origin);
}

glm::vec3 slideToSupport(const glm::vec3 &held, const glm::vec3 &fallback,
                         const std::function<bool(const glm::vec3 &)> &supported, int steps) {
  if (supported(held))
    return held;
  float off = 0.0f, on = 1.0f; // fractions of the way: not supported at `off`, taken as supported at `on`
  for (int step = 0; step < steps; ++step) {
    const float middle = 0.5f * (off + on);
    (supported(held + (fallback - held) * middle) ? on : off) = middle;
  }
  return held + (fallback - held) * on;
}

glm::vec3 snapInFrame(const glm::vec3 &point, const glm::vec3 &normal, const glm::quat &frameRotation,
                      const glm::vec3 &frameOrigin, float step) {
  const glm::quat inverse = glm::inverse(frameRotation);
  glm::vec3 local = inverse * (point - frameOrigin);
  const glm::vec3 magnitude = glm::abs(inverse * normal);
  const int k = magnitude.x >= magnitude.y && magnitude.x >= magnitude.z ? 0 : magnitude.y >= magnitude.z ? 1 : 2;
  const int i = (k + 1) % 3, j = (k + 2) % 3;
  local[i] = std::round(local[i] / step) * step;
  local[j] = std::round(local[j] / step) * step;
  const glm::vec3 world = frameRotation * local + frameOrigin;
  return world - normal * glm::dot(world - point, normal);
}

glm::quat pictureRotation(const glm::vec3 &normal, float heading) {
  const glm::vec3 up(0.0f, 1.0f, 0.0f);
  glm::quat rotation = glm::rotation(up, normal);
  // On ground, the shortest turn: on a hill the picture keeps its heading. On a wall that leaves it on its side.
  if (std::abs(normal.y) < 0.5f) {
    const glm::vec3 top = glm::normalize(up - normal * normal.y);
    rotation = glm::quat_cast(glm::mat3(glm::cross(top, normal), normal, -top));
  }
  return rotation * glm::angleAxis(glm::radians(heading), up);
}

float pictureHeading(const glm::quat &rotation) {
  const glm::quat turn = glm::inverse(pictureRotation(rotation * glm::vec3(0.0f, 1.0f, 0.0f), 0.0f)) * rotation;
  return glm::degrees(2.0f * std::atan2(turn.y, turn.w));
}

glm::vec2 moveInside(const std::vector<Border> &borders, const glm::vec2 &half) {
  glm::vec2 moved(0.0f);
  // One border after another until none asks for more. When they cannot all be kept it goes round and round between
  // them: the middle of the last round
  glm::vec2 round(0.0f);
  for (int pass = 0; pass < 64; ++pass) {
    bool still = true;
    round = glm::vec2(0.0f);
    for (const Border &border : borders) {
      const float reach = std::abs(border.outward.x) * half.x + std::abs(border.outward.y) * half.y;
      const float over = glm::dot(moved, border.outward) + reach - border.at;
      if (over > 1e-5f * (reach + 1e-3f)) {
        moved -= border.outward * over;
        still = false;
      }
      round += moved;
    }
    if (still)
      return moved;
  }
  return round / static_cast<float>(borders.size());
}

glm::vec3 keepWhole(const glm::vec3 &center, const glm::quat &rotation, const glm::vec2 &half, const Face &face) {
  const glm::vec3 right = rotation * glm::vec3(1.0f, 0.0f, 0.0f), bottom = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
  const auto worldOf = [&](const glm::vec2 &p) { return center + right * p.x + bottom * p.y; };
  // The last spot from `from` to `to` that the face is under
  const auto last = [&](const glm::vec2 &from, const glm::vec2 &to) {
    float on = 0.0f, off = 1.0f;
    for (int step = 0; step < 16; ++step) {
      const float middle = 0.5f * (on + off);
      (face.supported(worldOf(glm::mix(from, to, middle))) ? on : off) = middle;
    }
    return glm::mix(from, to, on);
  };
  std::vector<Border> borders;
  // Its way is as good as the rays that found it: nearly along the picture or square to another, it is taken as that.
  // A hair off, two sides that cannot both be kept would push the picture along them.
  const auto add = [&](glm::vec2 outward, const glm::vec2 &on) {
    const auto take = [&](const glm::vec2 &way) {
      for (const glm::vec2 &turned : {way, glm::vec2(-way.y, way.x), -way, glm::vec2(way.y, -way.x)})
        if (glm::dot(outward, turned) > 0.9998f) {
          outward = turned;
          return true;
        }
      return false;
    };
    bool taken = take(glm::vec2(1.0f, 0.0f));
    for (size_t i = 0; i < borders.size() && !taken; ++i)
      taken = take(borders[i].outward);
    borders.push_back({outward, glm::dot(on, outward)});
  };
  glm::vec2 at(0.0f);
  for (int round = 0; round < 4; ++round) {
    const size_t before = borders.size();
    for (const glm::vec2 way : {glm::vec2(1, 0), glm::vec2(-1, 0), glm::vec2(0, 1), glm::vec2(0, -1), glm::vec2(1, 1),
                                glm::vec2(-1, 1), glm::vec2(1, -1), glm::vec2(-1, -1)}) {
      glm::vec2 to = at + way * half * 0.999f;
      // Only up to the borders known already
      for (const Border &border : borders) {
        const float start = border.at - glm::dot(at, border.outward), over = glm::dot(to - at, border.outward);
        if (over > start)
          to = at + (to - at) * std::max(start / over - 1e-3f, 0.0f);
      }
      if (glm::distance(at, to) < 1e-3f * glm::length(half))
        continue;
      if (const auto wall = face.blocked(worldOf(at), worldOf(to))) {
        glm::vec2 outward(-glm::dot(wall->normal, right), -glm::dot(wall->normal, bottom));
        const float length = glm::length(outward);
        if (length < 0.1f)
          continue;
        outward /= length;
        const glm::vec3 apart = wall->point - center;
        add(outward, glm::vec2(glm::dot(apart, right), glm::dot(apart, bottom)));
        continue;
      }
      if (face.supported(worldOf(to)))
        continue;
      // The edge's way: from where it is on this ray to where it is on rays a little to a side. Near a corner of the
      // face one side goes around it: the one whose middle is not on the line is not used.
      const glm::vec2 edge = last(at, to), ray = to - at;
      for (float side : {1.0f, -1.0f}) {
        const auto beside = [&](float turn) {
          return last(at, at + ray * 1.2f + side * turn * glm::vec2(-ray.y, ray.x));
        };
        const glm::vec2 near = beside(0.03f), far = beside(0.06f), along = far - edge;
        const float length = glm::length(along);
        if (length < 1e-6f)
          continue;
        glm::vec2 outward = glm::vec2(along.y, -along.x) / length;
        if (glm::dot(outward, ray) < 0.0f)
          outward = -outward;
        if (std::abs(glm::dot(near - edge, outward)) > 0.02f * length)
          continue;
        add(outward, edge);
        break;
      }
    }
    if (borders.size() == before)
      break;
    const glm::vec2 moved = moveInside(borders, half);
    if (glm::distance(moved, at) < 1e-5f || !face.supported(worldOf(moved)))
      break;
    at = moved;
  }
  return worldOf(at);
}

glm::quat restingRotation(const glm::vec3 &normal, const glm::quat &rotation, bool lean) {
  const float length = glm::length(normal);
  if (!lean || length < 1e-6f)
    return rotation;
  return glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), normal / length) * rotation;
}

} // namespace surfacePlacement
