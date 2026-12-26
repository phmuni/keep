// Ways past what the navigation map does not know of: a crate, a body, somebody in a door. An agent that wants to walk
// and does not get anywhere asks for one (NavigationSystem::unstick).

#include "systems/scene/navigationMap.h"

#include "components/parent.h"
#include "components/rigidBody.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <limits>

namespace {
constexpr float kSkin = 0.05f;    // thinner than the body by this: it stands against what stopped it
constexpr float kWidest = 5.0f;   // how far to the side a way around is looked for
constexpr float kFarthest = 8.0f; // and how far back a place to let somebody by
constexpr float kRoom = 0.25f;    // left between two who pass each other

glm::vec3 sideOf(const glm::vec3 &forward) { return {-forward.z, 0.0f, forward.x}; } // its right
} // namespace

std::optional<glm::vec3> NavigationSystem::Map::clearTo(const Walker &walker, const glm::vec3 &from,
                                                        const glm::vec3 &to) const {
  // Over the map, with no wall or edge between
  Located start;
  if (!locate(from, walker.radius + kSkin, false, start))
    return std::nullopt;
  constexpr int kMost = 128;
  dtPolyRef passed[kMost];
  int count = 0;
  float hit = 0.0f, normal[3];
  if (dtStatusFailed(query->raycast(start.ref, glm::value_ptr(start.point), glm::value_ptr(to), &filter, &hit, normal,
                                    passed, &count, kMost)) ||
      hit < 1.0f || count == 0)
    return std::nullopt;
  glm::vec3 end = to;
  if (dtStatusFailed(query->getPolyHeight(passed[count - 1], glm::value_ptr(to), &end.y)))
    return std::nullopt;

  // And with nothing in the way that stops it: what moves counts, and who stands there
  const float radius = std::max(walker.radius - kSkin, 0.05f);
  const float low = settings.stepHeight + radius, high = std::max(walker.height - radius, low);
  QueryOptions options;
  options.layerMask = walker.layers;
  options.characters = true;
  options.accept = [&](Entity entity) {
    if (const RigidBody *body = components.tryGet<RigidBody>(entity); body && body->sensor)
      return false;
    for (int depth = 0; entity != -1 && depth < 32; ++depth) { // not what it carries
      if (entity == walker.entity)
        return false;
      const Parent *parent = components.tryGet<Parent>(entity);
      entity = parent ? parent->entity : -1;
    }
    return true;
  };
  const glm::vec3 bottom(0.0f, low, 0.0f), top(0.0f, high, 0.0f);
  if (!physics.sweepCapsule(start.point + bottom, start.point + top, end + bottom, end + top, radius, options).empty())
    return std::nullopt;
  return end;
}

float NavigationSystem::Map::walkLength(const glm::vec3 &from, const glm::vec3 &to) const {
  constexpr float kNone = std::numeric_limits<float>::infinity();
  constexpr int kMost = 256;
  Located start, goal;
  if (!locate(from, 1.0f, false, start) || !locate(to, 1.0f, false, goal))
    return kNone;
  dtPolyRef passed[kMost];
  int count = 0;
  if (dtStatusFailed(query->findPath(start.ref, goal.ref, glm::value_ptr(start.point), glm::value_ptr(goal.point),
                                     &filter, passed, &count, kMost)) ||
      count == 0 || passed[count - 1] != goal.ref)
    return kNone;
  float points[kMost * 3];
  int corners = 0;
  query->findStraightPath(glm::value_ptr(start.point), glm::value_ptr(goal.point), passed, count, points, nullptr,
                          nullptr, &corners, kMost);
  float length = 0.0f;
  for (int i = 1; i < corners; ++i)
    length += dtVdist(&points[static_cast<size_t>(i - 1) * 3], &points[static_cast<size_t>(i) * 3]);
  return length;
}

std::vector<glm::vec3> NavigationSystem::Map::wayAround(const Walker &walker, const glm::vec3 &forward,
                                                        const glm::vec3 &next, const glm::vec3 &onward,
                                                        bool leftFirst) const {
  const glm::vec3 right = sideOf(forward);
  const float body = walker.radius * 2.0f;
  const float remaining = walkLength(walker.feet, onward);
  const glm::vec3 toNext(next.x - walker.feet.x, 0.0f, next.z - walker.feet.z);
  // The nearest to the side is the shortest; past it, to where it was going, or as far ahead as there is room
  for (float aside = body; aside <= kWidest + walker.radius; aside += std::max(walker.radius, 0.25f)) {
    for (const bool left : {leftFirst, !leftFirst}) {
      const std::optional<glm::vec3> beside =
          clearTo(walker, walker.feet, walker.feet + right * (left ? -aside : aside));
      if (!beside)
        continue;
      if (glm::length(toNext) >= body + 2.0f && clearTo(walker, *beside, next))
        return {*beside};
      for (const float ahead : {body + 2.0f, body + 1.0f})
        if (const std::optional<glm::vec3> past = clearTo(walker, *beside, *beside + forward * ahead);
            past &&
            (std::isinf(remaining) || walkLength(*past, onward) < remaining - walker.radius)) // not along a wall
          return {*beside, *past};
    }
  }
  return {};
}

std::vector<glm::vec3> NavigationSystem::Map::wayAside(const Walker &walker, const glm::vec3 &forward,
                                                       float otherRadius) const {
  const glm::vec3 right = sideOf(forward);
  const float aside = walker.radius + otherRadius + kRoom;
  for (float back = 0.0f; back <= kFarthest; back += 0.5f) {
    std::optional<glm::vec3> behind = walker.feet;
    if (back > 0.0f && !(behind = clearTo(walker, walker.feet, walker.feet - forward * back)))
      return {}; // no farther than what is behind it
    for (const float side : {aside, -aside})
      if (const std::optional<glm::vec3> place = clearTo(walker, *behind, *behind + right * side))
        return back > 0.0f ? std::vector<glm::vec3>{*behind, *place} : std::vector<glm::vec3>{*place};
  }
  return {};
}
