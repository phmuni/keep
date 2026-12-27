#include "systems/render/decalFold.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <numeric>
#include <optional>
#include <queue>
#include <unordered_map>

namespace decals {
namespace {
constexpr size_t kMaxTriangles = 8000;  // laid on at most, the nearest: a decal too large for what it is on ends there
constexpr size_t kMaxPieces = 128;      // of a triangle, cut where others stand on it
constexpr size_t kMaxOut = 20000;       // triangles made
constexpr float kFacing = 0.17f;        // the surface it starts on is turned away less than 80 degrees
constexpr float kSmooth = 0.77f;        // two triangles less than 40 degrees apart are one rounded surface
constexpr float kMargin = 1.6f;         // laid a little past the paper's border, which relax() moves
constexpr int kCells = 20;              // cuts across what is around a torn corner, for the picture to give there
constexpr float kTurn = 6.28318530718f; // a full one

struct Corner {
  Cutter::Corner at;
  glm::vec3 world{0.0f};
  glm::vec2 sheet{0.0f}; // where on the paper, in world units from its middle: x to the right, y to the bottom
};

// A triangle, or what is left of one cut where another surface meets it: convex, wound around `normal` either way
struct Piece {
  std::vector<Corner> corners;
  glm::vec3 normal{0.0f};
  glm::vec3 right{0.0f}, bottom{0.0f}; // the paper's, on this piece
  int triangle = 0;
  bool laid = false;
  bool painted = false; // reached without leaving the paper (Sheet::reach)
  float cost = 0.0f;    // of getting there (Sheet::Step)
};

Corner between(const Corner &a, const Corner &b, float t) {
  Corner made;
  made.at = Cutter::mix(a.at, b.at, t);
  made.world = glm::mix(a.world, b.world, t);
  made.sheet = glm::mix(a.sheet, b.sheet, t);
  return made;
}

// What of a convex shape is where distance(corner) >= 0
template <typename Distance> std::vector<Corner> clipped(const std::vector<Corner> &shape, Distance distance) {
  std::vector<Corner> kept;
  for (size_t i = 0; i < shape.size(); ++i) {
    const Corner &from = shape[i], &to = shape[(i + 1) % shape.size()];
    const float before = distance(from), after = distance(to);
    if (before >= 0.0f)
      kept.push_back(from);
    if ((before >= 0.0f) != (after >= 0.0f))
      kept.push_back(between(from, to, before / (before - after)));
  }
  return kept;
}

glm::vec3 nearestOn(const glm::vec3 &p, const glm::vec3 &a, const glm::vec3 &b) {
  const glm::vec3 along = b - a;
  const float length2 = glm::dot(along, along);
  return length2 > 0.0f ? a + along * std::clamp(glm::dot(p - a, along) / length2, 0.0f, 1.0f) : a;
}

// The nearest point of a convex shape
glm::vec3 nearestOn(const glm::vec3 &p, const glm::vec3 *corners, size_t count, const glm::vec3 &normal) {
  bool in = true, out = true;
  for (size_t i = 0; i < count; ++i) {
    const glm::vec3 &a = corners[i], &b = corners[(i + 1) % count];
    const float side = glm::dot(glm::cross(b - a, p - a), normal);
    in = in && side >= 0.0f;
    out = out && side <= 0.0f;
  }
  if (in || out)
    return p - normal * glm::dot(p - corners[0], normal);
  glm::vec3 best = corners[0];
  float least = std::numeric_limits<float>::max();
  for (size_t i = 0; i < count; ++i) {
    const glm::vec3 near = nearestOn(p, corners[i], corners[(i + 1) % count]);
    const float apart = glm::dot(p - near, p - near);
    if (apart < least) {
      least = apart;
      best = near;
    }
  }
  return best;
}

glm::vec3 nearestOn(const glm::vec3 &p, const Piece &piece) {
  std::array<glm::vec3, 64> corners;
  const size_t count = std::min(piece.corners.size(), corners.size());
  for (size_t i = 0; i < count; ++i)
    corners[i] = piece.corners[i].world;
  return nearestOn(p, corners.data(), count, piece.normal);
}

// Numbered boxes in the space from one corner to another, to find those near a place
class Grid {
public:
  Grid(const glm::vec3 &low, const glm::vec3 &high)
      : m_low(low), m_cell(glm::max((high - low) / static_cast<float>(kSide), glm::vec3(1e-6f))), m_cells(kCells) {}
  void insert(const glm::vec3 &low, const glm::vec3 &high, int id) {
    each(low, high, [&](std::vector<int> &cell) { cell.push_back(id); });
    m_seen.resize(std::max(m_seen.size(), static_cast<size_t>(id) + 1), 0);
  }
  template <typename Visit> void near(const glm::vec3 &low, const glm::vec3 &high, Visit visit) {
    ++m_query;
    m_found.clear();
    each(low, high, [&](const std::vector<int> &cell) {
      for (int id : cell)
        if (m_seen[id] != m_query) {
          m_seen[id] = m_query;
          m_found.push_back(id);
        }
    });
    for (int id : m_found)
      visit(id);
  }

private:
  static constexpr int kSide = 16, kCells = kSide * kSide * kSide;
  template <typename Visit> void each(const glm::vec3 &low, const glm::vec3 &high, Visit visit) {
    const auto cell = [&](const glm::vec3 &at) {
      return glm::ivec3(glm::clamp((at - m_low) / m_cell, glm::vec3(0.0f), glm::vec3(kSide - 1)));
    };
    const glm::ivec3 from = cell(low), to = cell(high);
    for (int z = from.z; z <= to.z; ++z)
      for (int y = from.y; y <= to.y; ++y)
        for (int x = from.x; x <= to.x; ++x)
          visit(m_cells[(z * kSide + y) * kSide + x]);
  }
  glm::vec3 m_low;
  glm::vec3 m_cell;
  std::vector<std::vector<int>> m_cells;
  std::vector<uint32_t> m_seen;
  std::vector<int> m_found;
  uint32_t m_query = 0;
};

template <typename Points, typename At> void boundsOf(const Points &points, At at, glm::vec3 &low, glm::vec3 &high) {
  low = glm::vec3(std::numeric_limits<float>::max());
  high = -low;
  for (const auto &point : points) {
    low = glm::min(low, at(point));
    high = glm::max(high, at(point));
  }
}

// Where a triangle meets a plane, touching it included: false when it does not, or in a single point
bool meets(const glm::vec3 (&triangle)[3], const glm::vec3 &on, const glm::vec3 &normal, float touch, glm::vec3 &from,
           glm::vec3 &to) {
  float apart[3];
  for (int i = 0; i < 3; ++i) {
    apart[i] = glm::dot(triangle[i] - on, normal);
    if (std::abs(apart[i]) <= touch)
      apart[i] = 0.0f;
  }
  int count = 0;
  glm::vec3 points[3];
  for (int i = 0; i < 3; ++i) {
    const float a = apart[i], b = apart[(i + 1) % 3];
    if (a == 0.0f)
      points[count++] = triangle[i];
    if (a * b < 0.0f)
      points[count++] = glm::mix(triangle[i], triangle[(i + 1) % 3], a / (a - b));
  }
  if (count != 2)
    return false;
  from = points[0] - normal * glm::dot(points[0] - on, normal);
  to = points[1] - normal * glm::dot(points[1] - on, normal);
  return true;
}

// Cuts the pieces of a triangle along the line another one meets it at, where that is inside them
void split(std::vector<Piece> &pieces, const glm::vec3 &from, const glm::vec3 &to, float touch) {
  const glm::vec3 along = to - from;
  const float length = glm::length(along);
  if (!(length > touch))
    return;
  const size_t count = pieces.size();
  for (size_t p = 0; p < count && pieces.size() < kMaxPieces; ++p) {
    const std::vector<Corner> &shape = pieces[p].corners;
    glm::vec3 middle(0.0f);
    for (const Corner &corner : shape)
      middle += corner.world / static_cast<float>(shape.size());
    float first = 0.0f, last = 1.0f; // of the line, what is inside and not at the border
    for (size_t i = 0; i < shape.size() && first < last; ++i) {
      const glm::vec3 edge = shape[(i + 1) % shape.size()].world - shape[i].world;
      glm::vec3 inward = glm::cross(pieces[p].normal, edge);
      const float size = glm::length(inward);
      if (!(size > 0.0f))
        continue;
      inward /= glm::dot(inward, middle - shape[i].world) < 0.0f ? -size : size;
      const float start = glm::dot(from - shape[i].world, inward) - touch, change = glm::dot(along, inward);
      if (std::abs(change) < 1e-12f) {
        if (start < 0.0f)
          last = first;
      } else if (change > 0.0f)
        first = std::max(first, -start / change);
      else
        last = std::min(last, -start / change);
    }
    if ((last - first) * length <= touch)
      continue;
    const glm::vec3 across = glm::normalize(glm::cross(pieces[p].normal, along));
    Piece other = pieces[p];
    std::vector<Corner> one =
        clipped(shape, [&](const Corner &corner) { return glm::dot(corner.world - from, across); });
    other.corners = clipped(shape, [&](const Corner &corner) { return -glm::dot(corner.world - from, across); });
    if (one.size() < 3 || other.corners.size() < 3)
      continue;
    pieces[p].corners = std::move(one);
    pieces.push_back(std::move(other));
  }
}

// The part of a line on the paper: false when none of it is
bool insidePaper(const glm::vec2 &from, const glm::vec2 &to, const glm::vec2 &half, float &first, float &last) {
  first = 0.0f;
  last = 1.0f;
  const glm::vec2 along = to - from;
  for (int axis = 0; axis < 2; ++axis) {
    if (std::abs(along[axis]) < 1e-12f) {
      if (std::abs(from[axis]) > half[axis])
        return false;
      continue;
    }
    const float a = (-half[axis] - from[axis]) / along[axis], b = (half[axis] - from[axis]) / along[axis];
    first = std::max(first, std::min(a, b));
    last = std::min(last, std::max(a, b));
  }
  return first < last;
}

class Sheet {
public:
  Sheet(const glm::mat4 &box, std::vector<FoldTriangle> triangles) : m_triangles(std::move(triangles)) {
    m_middle = glm::vec3(box[3]);
    m_half = 0.5f * glm::vec2(glm::length(glm::vec3(box[0])), glm::length(glm::vec3(box[2])));
    m_depth = 0.5f * glm::length(glm::vec3(box[1]));
    m_right = glm::normalize(glm::vec3(box[0]));
    m_up = glm::normalize(glm::vec3(box[1]));
    m_bottom = glm::normalize(glm::vec3(box[2]));
    m_radius = glm::length(m_half) + m_depth;
    m_error = 1e-6f * std::min(m_radius, 1000.0f);
    m_touch = std::clamp(glm::length(m_half) * 0.005f, 1e-5f, 0.02f);
  }

  std::vector<FoldedTriangle> lay() {
    cutUp();
    Grid grid(m_low, m_high);
    for (size_t i = 0; i < m_pieces.size(); ++i) {
      glm::vec3 low, high;
      boundsOf(m_pieces[i].corners, [](const Corner &corner) { return corner.world; }, low, high);
      grid.insert(low - m_touch, high + m_touch, static_cast<int>(i));
    }
    if (!start())
      return {};
    goOn(m_first, grid);
    while (!m_steps.empty()) {
      const Step step = m_steps.top();
      m_steps.pop();
      if (m_pieces[step.to].laid)
        continue;
      bend(step);
      m_pieces[step.to].cost = step.cost;
      goOn(step.to, grid);
    }
    reach();
    if (m_uneven || m_torn) {
      if (m_torn)
        refine();
      else
        m_join = joining();
      relax();
    }
    return pieces();
  }

private:
  // Over an edge to a piece not laid yet
  struct Step {
    // How far it is from the paper's middle, and how much was bent on the way: the least first, so a floor is laid all
    // around a crate before the paper that went up one side of the crate comes down on the other
    float cost;
    int from, to;
    glm::vec3 at, along; // the edge: a point of it, and the way it goes on `to`
    bool operator<(const Step &o) const { return cost > o.cost; }
  };

  // The triangles near enough, in pieces where others meet them
  void cutUp() {
    std::vector<std::pair<float, int>> near;
    for (size_t i = 0; i < m_triangles.size(); ++i) {
      FoldTriangle &triangle = m_triangles[i];
      glm::vec3 normal = glm::cross(triangle.world[1] - triangle.world[0], triangle.world[2] - triangle.world[0]);
      const float area = glm::length(normal);
      if (!(area > 1e-14f) || !std::isfinite(area))
        continue;
      normal /= area;
      const float apart = glm::distance(m_middle, nearestOn(m_middle, triangle.world, 3, normal));
      if (!(apart <= m_radius))
        continue;
      triangle.facing = glm::dot(normal, triangle.facing) < 0.0f ? -normal : normal;
      near.emplace_back(apart, static_cast<int>(i));
    }
    if (near.size() > kMaxTriangles) {
      std::nth_element(near.begin(), near.begin() + kMaxTriangles, near.end());
      near.resize(kMaxTriangles);
      std::sort(near.begin(), near.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
    }
    // Around what is there, which may be far less than the picture could cover
    m_low = glm::vec3(std::numeric_limits<float>::max());
    m_high = -m_low;
    for (const auto &[apart, index] : near)
      for (const glm::vec3 &at : m_triangles[index].world) {
        m_low = glm::min(m_low, at);
        m_high = glm::max(m_high, at);
      }
    m_low = glm::max(m_low, m_middle - m_radius);
    m_high = glm::min(m_high, m_middle + m_radius);
    Grid grid(m_low, m_high);
    for (size_t n = 0; n < near.size(); ++n) {
      glm::vec3 low, high;
      boundsOf(m_triangles[near[n].second].world, [](const glm::vec3 &at) { return at; }, low, high);
      grid.insert(low - m_touch, high + m_touch, static_cast<int>(n));
    }
    std::vector<Piece> made;
    for (size_t n = 0; n < near.size(); ++n) {
      const FoldTriangle &triangle = m_triangles[near[n].second];
      made.assign(1, Piece{});
      made[0].normal = triangle.facing;
      made[0].triangle = near[n].second;
      for (int k = 0; k < 3; ++k)
        made[0].corners.push_back({triangle.corners[k], triangle.world[k], glm::vec2(0.0f)});
      glm::vec3 low, high;
      boundsOf(triangle.world, [](const glm::vec3 &at) { return at; }, low, high);
      grid.near(low, high, [&](int other) {
        const FoldTriangle &against = m_triangles[near[other].second];
        glm::vec3 from, to;
        if (other != static_cast<int>(n) && std::abs(glm::dot(against.facing, triangle.facing)) < 0.9998f &&
            meets(against.world, triangle.world[0], triangle.facing, m_touch, from, to))
          split(made, from, to, m_touch);
      });
      for (Piece &piece : made)
        m_pieces.push_back(std::move(piece));
    }
  }

  void put(Piece &piece, const glm::vec3 &at, const glm::vec2 &sheet) {
    piece.laid = true;
    for (Corner &corner : piece.corners) {
      const glm::vec3 apart = corner.world - at;
      corner.sheet = sheet + glm::vec2(glm::dot(apart, piece.right), glm::dot(apart, piece.bottom));
    }
  }

  // Lays the first piece: the one the box's axis goes through nearest to the middle, or the nearest one
  bool start() {
    int best = -1;
    glm::vec3 at(0.0f);
    float least = std::numeric_limits<float>::max();
    for (size_t i = 0; i < m_pieces.size(); ++i) {
      const Piece &piece = m_pieces[i];
      const float facing = glm::dot(piece.normal, m_up);
      if ((m_triangles[piece.triangle].bothSides ? std::abs(facing) : facing) < kFacing)
        continue;
      const float height = glm::dot(piece.corners[0].world - m_middle, piece.normal) / facing;
      const glm::vec3 through = m_middle + m_up * height;
      glm::vec3 near = nearestOn(through, piece);
      const bool on = std::abs(height) <= m_depth && glm::distance(near, through) <= m_touch;
      if (!on)
        near = nearestOn(m_middle, piece);
      const glm::vec3 apart = near - m_middle;
      if (std::abs(glm::dot(apart, m_up)) > m_depth || std::abs(glm::dot(apart, m_right)) > m_half.x ||
          std::abs(glm::dot(apart, m_bottom)) > m_half.y)
        continue;
      // What is beside the axis only counts when nothing is on it. Of two as near, the one above: the other is under it
      const float distance = on ? std::abs(height) - height * 1e-3f : glm::length(apart) + 4.0f * m_radius;
      if (distance < least) {
        least = distance;
        best = static_cast<int>(i);
        at = near;
      }
    }
    if (best < 0)
      return false;
    Piece &piece = m_pieces[best];
    if (glm::dot(piece.normal, m_up) < 0.0f)
      piece.normal = -piece.normal;
    // Turned the least that lays it on the piece
    const glm::vec3 axis = glm::cross(m_up, piece.normal);
    const float sine = glm::length(axis);
    const glm::mat3 turn =
        sine > 1e-6f
            ? glm::mat3(glm::rotate(glm::mat4(1.0f), std::atan2(sine, glm::dot(m_up, piece.normal)), axis / sine))
            : glm::mat3(1.0f);
    piece.right = turn * m_right;
    piece.bottom = turn * m_bottom;
    const glm::vec3 apart = at - m_middle;
    put(piece, at, glm::vec2(glm::dot(apart, m_right), glm::dot(apart, m_bottom)));
    m_first = best;
    m_start = at;
    return true;
  }

  static glm::vec3 centerOf(const Piece &piece) {
    glm::vec3 sum(0.0f);
    for (const Corner &corner : piece.corners)
      sum += corner.world;
    return sum / static_cast<float>(piece.corners.size());
  }
  // The way from an edge into a piece, along it and square to the edge
  static glm::vec3 inward(const Piece &piece, const glm::vec3 &at, const glm::vec3 &along) {
    const glm::vec3 in = centerOf(piece) - at;
    const glm::vec3 square = in - along * glm::dot(in, along);
    const float length = glm::length(square);
    return length > 0.0f ? square / length : glm::vec3(0.0f);
  }

  // Lays a piece as the paper goes on over the edge
  void bend(const Step &step) {
    const Piece &from = m_pieces[step.from];
    Piece &to = m_pieces[step.to];
    const glm::vec3 back = inward(from, step.at, step.along), on = inward(to, step.at, step.along);
    to.right = step.along * glm::dot(from.right, step.along) - on * glm::dot(from.right, back);
    to.bottom = step.along * glm::dot(from.bottom, step.along) - on * glm::dot(from.bottom, back);
    // Seen from the side the paper is on, whatever way it winds
    const float angle = angleTo(from, back, on);
    if (glm::dot(to.normal, back * std::sin(angle) - from.normal * std::cos(angle)) < 0.0f)
      to.normal = -to.normal;
    const Corner &corner = from.corners[0];
    const glm::vec3 apart = step.at - corner.world;
    put(to, step.at, corner.sheet + glm::vec2(glm::dot(apart, from.right), glm::dot(apart, from.bottom)));
  }

  // From one piece to another over their edge, through the open side: 90 degrees up a wall, 180 on flat ground, 270
  // over the edge of a table
  static float angleTo(const Piece &from, const glm::vec3 &back, const glm::vec3 &on) {
    const float angle = std::atan2(glm::dot(on, from.normal), glm::dot(on, back));
    return angle < 0.0f ? angle + kTurn : angle;
  }

  // Finds what the paper goes on to over each edge of a piece
  void goOn(int index, Grid &grid) {
    struct Beyond {
      float first, last; // along the edge
      float angle;
      int piece;
      glm::vec3 along;
    };
    std::vector<Beyond> found;
    std::vector<float> ends;
    const Piece &piece = m_pieces[index];
    for (size_t i = 0; i < piece.corners.size(); ++i) {
      const Corner &a = piece.corners[i], &b = piece.corners[(i + 1) % piece.corners.size()];
      const float length = glm::distance(a.world, b.world);
      float first, last;
      if (!(length > 1e-7f) || !insidePaper(a.sheet, b.sheet, m_half * kMargin, first, last))
        continue;
      first *= length;
      last *= length;
      const glm::vec3 along = (b.world - a.world) / length, back = inward(piece, a.world, along);
      const glm::vec3 from = a.world + along * first, to = a.world + along * last;
      found.clear();
      grid.near(glm::min(from, to) - m_touch, glm::max(from, to) + m_touch, [&](int other) {
        const Piece &next = m_pieces[other];
        if (other == index)
          return;
        for (size_t k = 0; k < next.corners.size(); ++k) {
          const glm::vec3 &c = next.corners[k].world, &d = next.corners[(k + 1) % next.corners.size()].world;
          const float size = glm::distance(c, d);
          const float touch = std::min(2.0f * m_touch, 0.2f * std::min(length, size)) + m_error;
          const float atC = glm::dot(c - a.world, along), atD = glm::dot(d - a.world, along);
          if (!(size > 1e-7f) || glm::distance(c, a.world + along * atC) > touch ||
              glm::distance(d, a.world + along * atD) > touch)
            continue;
          Beyond beyond{std::max(std::min(atC, atD), first), std::min(std::max(atC, atD), last), 0.0f, other,
                        (d - c) / (atD < atC ? -size : size)};
          if (!(beyond.last - beyond.first > 1e-4f * std::min(length, size)))
            continue;
          const glm::vec3 on = inward(next, c, beyond.along);
          beyond.angle = angleTo(piece, back, on);
          // Folded back on itself, or turned the other way: what is seen of it is not on this side
          if (beyond.angle < 0.02f || beyond.angle > kTurn - 0.02f)
            continue;
          const float side =
              glm::dot(next.normal, back * std::sin(beyond.angle) - piece.normal * std::cos(beyond.angle));
          if (side < 0.0f && !m_triangles[next.triangle].bothSides)
            continue;
          found.push_back(beyond);
        }
      });
      // Several may meet along it: at each stretch the paper goes to the first one around from its open side
      ends.clear();
      for (const Beyond &beyond : found) {
        ends.push_back(beyond.first);
        ends.push_back(beyond.last);
      }
      std::sort(ends.begin(), ends.end());
      for (size_t e = 0; e + 1 < ends.size(); ++e) {
        const float middle = 0.5f * (ends[e] + ends[e + 1]);
        if (!(ends[e + 1] - ends[e] > 1e-5f * length))
          continue;
        const Beyond *best = nullptr;
        for (const Beyond &beyond : found)
          if (beyond.first < middle && middle < beyond.last && (!best || beyond.angle < best->angle))
            best = &beyond;
        if (!best)
          continue;
        const glm::vec2 start = glm::mix(a.sheet, b.sheet, ends[e] / length);
        const glm::vec2 end = glm::mix(a.sheet, b.sheet, ends[e + 1] / length);
        const float apart = glm::length(nearestOn(glm::vec3(0.0f), glm::vec3(start, 0.0f), glm::vec3(end, 0.0f)));
        const float bent = std::abs(best->angle - 0.5f * kTurn) / (0.25f * kTurn); // 1: a right angle
        // Farther than the picture's own corners, the face may only seem to end: the rest of it was too far to be among
        // the triangles (see cutUp)
        if (bent > 0.01f && apart > glm::length(m_half))
          continue;
        m_links.push_back({index, best->piece, a.world + along * ends[e], a.world + along * ends[e + 1]});
        if (m_pieces[best->piece].laid) {
          meet(piece, m_pieces[best->piece], a.world + along * ends[e], a.world + along * ends[e + 1]);
          continue;
        }
        const float cost = std::max(piece.cost, apart) + (bent > 0.01f ? bent * m_radius : 0.0f);
        m_steps.push({cost, index, best->piece, a.world + along * middle, best->along});
      }
    }
  }

  // Where the paper of a piece has a point of the world
  static glm::vec2 sheetAt(const Piece &piece, const glm::vec3 &at) {
    const glm::vec3 apart = at - piece.corners[0].world;
    return piece.corners[0].sheet + glm::vec2(glm::dot(apart, piece.right), glm::dot(apart, piece.bottom));
  }

  // What of it is painted: what can be reached from the first piece without leaving the paper. Laid a little past its
  // border, it could go around a table and come back into the picture on the floor.
  void reach() {
    std::vector<std::vector<int>> next(m_pieces.size());
    for (const Link &link : m_links) {
      const Piece &one = m_pieces[link.one], &other = m_pieces[link.other];
      if (!one.laid || !other.laid)
        continue;
      // Joined corners are at one spot of the paper, wherever that is by now
      const glm::vec2 from = link.joined ? one.corners[link.corners[0]].sheet : sheetAt(one, link.from);
      const glm::vec2 to = link.joined ? one.corners[link.corners[1]].sheet : sheetAt(one, link.to);
      float first, last;
      if ((!link.joined && std::max(glm::distance(from, sheetAt(other, link.from)),
                                    glm::distance(to, sheetAt(other, link.to))) > 2.0f * agreement()) ||
          !insidePaper(from, to, m_half, first, last))
        continue;
      next[link.one].push_back(link.other);
      next[link.other].push_back(link.one);
    }
    std::vector<int> open;
    m_pieces[m_first].painted = true;
    for (size_t p = 0; p < m_pieces.size(); ++p) // again after relax(), what was painted is
      if (m_pieces[p].painted)
        open.push_back(static_cast<int>(p));
    while (!open.empty()) {
      const int piece = open.back();
      open.pop_back();
      for (int other : next[piece])
        if (!m_pieces[other].painted) {
          m_pieces[other].painted = true;
          open.push_back(other);
        }
    }
  }

  // Two pieces laid by different ways, side by side along an edge: whether their paper agrees there
  void meet(const Piece &one, const Piece &other, const glm::vec3 &from, const glm::vec3 &to) {
    const glm::vec2 first = sheetAt(one, from) - sheetAt(other, from), last = sheetAt(one, to) - sheetAt(other, to);
    float in, out;
    if (std::max(glm::length(first), glm::length(last)) <= agreement() ||
        (!insidePaper(sheetAt(one, from), sheetAt(one, to), m_half, in, out) &&
         !insidePaper(sheetAt(other, from), sheetAt(other, to), m_half, in, out)))
      return;
    if (glm::dot(one.normal, other.normal) >= kSmooth)
      m_uneven = true;
    else if (const auto at = tip(first, last, from, to); at && missing(one, other, from, to, *at))
      m_torn = true;
  }
  float agreement() const { return 3.0f * m_touch; }

  // Along an edge the paper of its two sides is `first` apart at one end and `last` at the other. Around the corner of
  // a box it is a turn apart, about that corner: the place on the edge's line where they agree. None: they came from
  // different places, such as the floor behind a crate and what went over the crate, and stay apart.
  std::optional<glm::vec3> tip(const glm::vec2 &first, const glm::vec2 &last, const glm::vec3 &from,
                               const glm::vec3 &to) const {
    const glm::vec2 change = last - first;
    const float length = glm::distance(from, to), change2 = glm::dot(change, change);
    // A turn of 120 degrees is 1.73 of the way apart
    if (!(change2 > 1e-4f * length * length) || change2 > 3.0f * length * length)
      return std::nullopt;
    const float t = -glm::dot(first, change) / change2;
    if (glm::length(first + change * t) > 2.0f * agreement())
      return std::nullopt;
    return from + (to - from) * t;
  }

  // Whether paper is missing between the two sides of such an edge, as over the corner of a table. Around the foot of a
  // crate there is too much instead: brought together, the crate's sides would be crushed, so they stay apart.
  static bool missing(const Piece &one, const Piece &other, const glm::vec3 &from, const glm::vec3 &to,
                      const glm::vec3 &tip) {
    const glm::vec3 &end = glm::distance(from, tip) > glm::distance(to, tip) ? from : to;
    const glm::vec2 corner = sheetAt(one, tip), along = sheetAt(one, end) - corner;
    const glm::vec2 across = sheetAt(other, end) - sheetAt(other, tip), in = sheetAt(one, centerOf(one)) - corner;
    return (along.x * across.y - along.y * across.x) * (along.x * in.y - along.y * in.x) < 0.0f;
  }

  static float areaOf(const Piece &piece) {
    glm::vec3 twice(0.0f);
    for (size_t c = 2; c < piece.corners.size(); ++c)
      twice += glm::cross(piece.corners[c - 1].world - piece.corners[0].world,
                          piece.corners[c].world - piece.corners[0].world);
    return 0.5f * glm::length(twice);
  }
  // A sliver left by a cut: thinner than things that touch, so the pieces beside it are joined to each other
  bool sliver(const Piece &part, float whole) const {
    float longest = 0.0f;
    for (size_t c = 0; c < part.corners.size(); ++c)
      longest =
          std::max(longest, glm::distance(part.corners[c].world, part.corners[(c + 1) % part.corners.size()].world));
    const float area = areaOf(part);
    return area < 0.05f * whole && area <= 0.125f * joiningOf(part) * longest;
  }

  // How far apart corners at one place may be: as things that touch, but never so far that a fine mesh would be taken
  // for one point. On a rounded surface it is one distance for all that is laid.
  float joining() const {
    float shortest = 2.0f * m_touch;
    for (const Piece &piece : m_pieces)
      for (size_t c = 0; piece.laid && c < piece.corners.size(); ++c)
        shorten(shortest, piece.corners[c].world, piece.corners[(c + 1) % piece.corners.size()].world);
    return std::max(shortest, m_error);
  }
  // Around a corner each piece has its own, by the triangle it is of (what others cut off it may be as small as it
  // likes): one fine model would keep walls that almost touch from being joined
  float joiningOf(const Piece &piece) const {
    if (!m_torn)
      return m_join;
    float shortest = 2.0f * m_touch;
    const FoldTriangle &triangle = m_triangles[piece.triangle];
    for (int k = 0; k < 3; ++k)
      shorten(shortest, triangle.world[k], triangle.world[(k + 1) % 3]);
    return std::max(shortest, m_error);
  }
  void shorten(float &shortest, const glm::vec3 &from, const glm::vec3 &to) const {
    const float length = glm::distance(from, to);
    if (length > 10.0f * m_error)
      shortest = std::min(shortest, 0.25f * length);
  }

  // Cuts what is laid into small cells, the same on both sides of every edge: large faces cannot give otherwise
  void refine() {
    const float cell = 2.0f * glm::length(m_half) / kCells;
    std::vector<Piece> made;
    std::vector<Piece> cut;
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      if (!m_pieces[p].laid)
        continue;
      Piece piece = m_pieces[p];
      for (int side = 0; side < 4 && piece.corners.size() >= 3; ++side) { // no farther than the picture can come
        const float sign = side % 2 ? -1.0f : 1.0f, end = m_half[side / 2] * kMargin;
        piece.corners = clipped(piece.corners, [&](const Corner &c) { return end - sign * c.sheet[side / 2]; });
      }
      if (piece.corners.size() < 3)
        continue;
      const float whole = areaOf(piece);
      float longest = 0.0f;
      for (const Corner &one : piece.corners)
        for (const Corner &other : piece.corners)
          longest = std::max(longest, glm::distance(one.world, other.world));
      const bool small = longest < cell; // it gives as it is
      cut.assign(1, std::move(piece));
      for (const glm::vec3 &axis : {m_right, m_up, m_bottom}) {
        // Off the middle, where the faces a decal is put on are
        const auto along = [&](const Corner &c) { return glm::dot(c.world - m_middle, axis) / cell + 0.37f; };
        if (small)
          break;
        std::vector<Piece> next;
        for (Piece &rest : cut) {
          float low = std::numeric_limits<float>::max(), high = -low;
          for (const Corner &corner : rest.corners) {
            low = std::min(low, along(corner));
            high = std::max(high, along(corner));
          }
          // Counted, since the numbers may be too large for 1 to change them. The paper is not more cells across.
          const float before = std::floor(low);
          for (int plane = 1; plane <= 4 * kCells && before + static_cast<float>(plane) < high; ++plane) {
            if (rest.corners.size() < 3)
              break;
            const float at = before + static_cast<float>(plane);
            Piece part = rest;
            part.corners = clipped(rest.corners, [&](const Corner &c) { return at - along(c); });
            rest.corners = clipped(rest.corners, [&](const Corner &c) { return along(c) - at; });
            if (part.corners.size() >= 3)
              next.push_back(std::move(part));
          }
          if (rest.corners.size() >= 3)
            next.push_back(std::move(rest));
        }
        cut = std::move(next);
      }
      for (Piece &part : cut) {
        glm::vec2 center(0.0f);
        for (const Corner &corner : part.corners)
          center += corner.sheet / static_cast<float>(part.corners.size());
        if (sliver(part, whole))
          continue;
        // What came back into the picture from outside of it (see reach) is not part of it, and would pull on it
        if (part.painted || glm::any(glm::greaterThan(glm::abs(center), m_half)))
          made.push_back(std::move(part));
      }
      if (made.size() > 2 * kMaxTriangles)
        return; // it gives in the pieces it has
    }
    m_pieces = std::move(made);
  }

  // Numbers for the places of the corners, the same for those that touch
  class Places {
  public:
    // The farthest that any two are joined
    explicit Places(float touch) : m_touch(touch) {}
    int find(const glm::vec3 &at, float touch) const {
      const glm::ivec3 cell = cellOf(at);
      for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
          for (int x = -1; x <= 1; ++x) {
            const auto found = m_cells.find(keyOf(cell + glm::ivec3(x, y, z)));
            if (found == m_cells.end())
              continue;
            for (int id : found->second)
              if (glm::distance(m_at[id], at) <= std::min(touch, m_near[id]))
                return id;
          }
      return -1;
    }
    int add(const glm::vec3 &at, float touch) {
      int id = find(at, touch);
      if (id < 0) {
        id = static_cast<int>(m_at.size());
        m_at.push_back(at);
        m_near.push_back(touch);
        m_cells[keyOf(cellOf(at))].push_back(id);
      }
      return id;
    }
    const std::vector<glm::vec3> &all() const { return m_at; }

  private:
    glm::ivec3 cellOf(const glm::vec3 &at) const {
      return glm::ivec3(glm::floor(glm::clamp(at / m_touch, -1e9f, 1e9f)));
    }
    static uint64_t keyOf(const glm::ivec3 &cell) {
      uint64_t hash = 1469598103934665603ull;
      for (int axis = 0; axis < 3; ++axis)
        hash = (hash ^ static_cast<uint32_t>(cell[axis])) * 1099511628211ull;
      return hash;
    }
    float m_touch;
    std::vector<glm::vec3> m_at;
    std::vector<float> m_near; // how far each is joined
    std::unordered_map<uint64_t, std::vector<int>> m_cells;
  };

  // Where the corner of one piece is in the middle of another's edge, that one gets a corner there too
  void share(const Places &places) {
    Grid grid(m_low, m_high);
    const std::vector<glm::vec3> &all = places.all();
    for (size_t id = 0; id < all.size(); ++id)
      grid.insert(all[id], all[id], static_cast<int>(id));
    std::vector<std::pair<float, int>> on;
    std::vector<Corner> corners;
    for (Piece &piece : m_pieces) {
      if (!piece.laid)
        continue;
      corners.clear();
      for (size_t c = 0; c < piece.corners.size(); ++c) {
        const Corner &a = piece.corners[c], &b = piece.corners[(c + 1) % piece.corners.size()];
        corners.push_back(a);
        const glm::vec3 along = b.world - a.world;
        const float length = glm::length(along);
        if (!(length > 2.0f * m_touch))
          continue;
        on.clear();
        grid.near(glm::min(a.world, b.world) - 2.0f * m_touch, glm::max(a.world, b.world) + 2.0f * m_touch,
                  [&](int id) {
                    const float t = glm::dot(all[id] - a.world, along) / (length * length);
                    if (t * length > 2.0f * m_touch && (1.0f - t) * length > 2.0f * m_touch &&
                        glm::distance(all[id], a.world + along * t) <= 2.0f * m_touch)
                      on.emplace_back(t, id);
                  });
        std::sort(on.begin(), on.end());
        for (const auto &[t, id] : on)
          corners.push_back(between(a, b, t));
      }
      piece.corners = corners;
    }
  }

  // A rounded surface does not lie flat, nor does the corner of a box: pieces reached by different ways do not agree on
  // where their corners are on the paper. Those of one rounded surface, or around one corner, are joined and share the
  // difference with what is around them, instead of tearing.
  void relax() {
    struct Use {
      int piece, corner;
    };
    Places places(std::max(2.0f * m_touch, m_error));
    for (const Piece &piece : m_pieces)
      if (piece.laid)
        for (const Corner &corner : piece.corners)
          places.add(corner.world, joiningOf(piece));
    share(places);
    std::vector<Use> uses;
    std::vector<int> placeOf, joined, firstUse(m_pieces.size(), 0);
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      firstUse[p] = static_cast<int>(uses.size());
      if (m_pieces[p].laid)
        for (size_t c = 0; c < m_pieces[p].corners.size(); ++c) {
          uses.push_back({static_cast<int>(p), static_cast<int>(c)});
          placeOf.push_back(places.add(m_pieces[p].corners[c].world, joiningOf(m_pieces[p])));
        }
    }
    joined.resize(uses.size());
    std::iota(joined.begin(), joined.end(), 0);
    const auto rootOf = [&](int use) {
      while (joined[use] != use)
        use = joined[use] = joined[joined[use]];
      return use;
    };
    const auto cornerOf = [&](int use) -> Corner & { return m_pieces[uses[use].piece].corners[uses[use].corner]; };

    // Edges by the places of their two ends, and all that have each
    m_links.clear();
    std::unordered_map<uint64_t, std::vector<std::pair<int, int>>> edges;
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      const Piece &piece = m_pieces[p];
      const int count = static_cast<int>(piece.corners.size());
      for (int c = 0; piece.laid && c < count; ++c) {
        int a = firstUse[p] + c, b = firstUse[p] + (c + 1) % count;
        if (placeOf[a] == placeOf[b]) {
          joined[rootOf(a)] = rootOf(b);
          continue;
        }
        if (placeOf[b] < placeOf[a])
          std::swap(a, b);
        std::vector<std::pair<int, int>> &same =
            edges[static_cast<uint64_t>(placeOf[a]) << 32 | static_cast<uint32_t>(placeOf[b])];
        for (const auto &[otherA, otherB] : same) {
          const Piece &other = m_pieces[uses[otherA].piece];
          const glm::vec2 first = cornerOf(a).sheet - cornerOf(otherA).sheet;
          const glm::vec2 last = cornerOf(b).sheet - cornerOf(otherB).sheet;
          const float most = std::max(glm::length(first), glm::length(last));
          bool join = most <= agreement();
          if (!join && glm::dot(other.normal, piece.normal) >= kSmooth)
            join = most <= 0.35f * std::max(glm::length(cornerOf(a).sheet), glm::length(cornerOf(b).sheet));
          else if (!join && m_torn) {
            const auto at = tip(first, last, cornerOf(a).world, cornerOf(b).world);
            join = at && places.find(*at, 2.0f * m_touch) >= 0 &&
                   missing(piece, other, cornerOf(a).world, cornerOf(b).world, *at);
          }
          if (join) {
            m_links.push_back({static_cast<int>(p),
                               uses[otherA].piece,
                               cornerOf(a).world,
                               cornerOf(b).world,
                               true,
                               {uses[a].corner, uses[b].corner}});
            joined[rootOf(a)] = rootOf(otherA);
            joined[rootOf(b)] = rootOf(otherB);
          }
        }
        same.emplace_back(a, b);
      }
    }

    // Small cells may touch at a place with no whole edge in common: on one face and at one spot of the paper it is the
    // same point
    if (m_torn) {
      std::vector<std::vector<int>> usesAt(places.all().size());
      for (size_t use = 0; use < uses.size(); ++use)
        usesAt[placeOf[use]].push_back(static_cast<int>(use));
      for (const std::vector<int> &here : usesAt)
        for (size_t a = 1; a < here.size(); ++a)
          for (size_t b = 0; b < a; ++b)
            if (glm::dot(m_pieces[uses[here[a]].piece].normal, m_pieces[uses[here[b]].piece].normal) > 0.9998f &&
                glm::distance(cornerOf(here[a]).sheet, cornerOf(here[b]).sheet) <= agreement()) {
              joined[rootOf(here[a])] = rootOf(here[b]);
              break;
            }
    }

    // Corners at one place may be as far apart as things that touch: each keeps its own way from the place
    const auto offsetOf = [&](int use) {
      const glm::vec3 off = cornerOf(use).world - places.all()[placeOf[use]];
      const Piece &piece = m_pieces[uses[use].piece];
      return glm::vec2(glm::dot(off, piece.right), glm::dot(off, piece.bottom));
    };
    std::vector<glm::vec2> offsets(uses.size());
    for (size_t use = 0; use < uses.size(); ++use) {
      offsets[use] = offsetOf(static_cast<int>(use));
      cornerOf(static_cast<int>(use)).sheet -= offsets[use];
    }

    // Each corner goes where the pieces it is of would have it, each turned as its corners are now, over and over. What
    // is joined starts as far apart as it was laid, with nothing bent, and is brought together little by little: put
    // together at once, the cells beside a tear would start inside out and stay so.
    std::vector<int> point(uses.size(), -1);
    std::vector<glm::vec2> at;
    std::vector<std::vector<int>> usesOf;
    for (size_t use = 0; use < uses.size(); ++use) {
      const int root = rootOf(static_cast<int>(use));
      if (point[root] < 0) {
        point[root] = static_cast<int>(at.size());
        at.emplace_back(0.0f);
        usesOf.emplace_back();
      }
      point[use] = point[root];
      at[point[use]] += cornerOf(static_cast<int>(use)).sheet;
      usesOf[point[use]].push_back(static_cast<int>(use));
    }
    for (size_t p = 0; p < at.size(); ++p)
      at[p] /= static_cast<float>(usesOf[p].size());
    // The piece in the middle stays as it was laid
    int middle = -1;
    float least = std::numeric_limits<float>::max();
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      if (!m_pieces[p].painted)
        continue;
      const float apart = glm::length(sheetAt(m_pieces[p], nearestOn(m_start, m_pieces[p]))) +
                          glm::distance(m_start, nearestOn(m_start, m_pieces[p]));
      if (apart < least) {
        least = apart;
        middle = static_cast<int>(p);
      }
    }
    if (middle < 0)
      return;
    std::vector<bool> held(at.size(), false);
    for (size_t c = 0; c < m_pieces[middle].corners.size(); ++c) {
      const int use = firstUse[middle] + static_cast<int>(c);
      held[point[use]] = true;
      at[point[use]] = cornerOf(use).sheet;
    }
    std::vector<glm::vec2> apart(uses.size()); // what each corner was laid away from the place it is joined at
    for (size_t use = 0; use < uses.size(); ++use)
      apart[use] = cornerOf(static_cast<int>(use)).sheet - at[point[use]];
    float open = 1.0f; // how much of that is left
    const auto sheetOf = [&](int use) { return at[point[use]] + apart[use] * open; };
    std::vector<glm::vec2> turned(m_pieces.size(), glm::vec2(1.0f, 0.0f)); // cosine and sine
    // How much each side of a piece (from its corner to the next) counts: all give by as much of their length, so small
    // cells are not crushed between large ones
    std::vector<float> weights(uses.size(), 1.0f);
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      const std::vector<Corner> &corners = m_pieces[p].corners;
      if (!m_pieces[p].laid || !m_torn)
        continue;
      float area = 0.0f;
      for (size_t c = 0; c < corners.size(); ++c) {
        const glm::vec2 a = corners[c].sheet, b = corners[(c + 1) % corners.size()].sheet;
        area += 0.5f * (a.x * b.y - a.y * b.x);
      }
      for (size_t c = 0; c < corners.size(); ++c) {
        const glm::vec2 side = corners[(c + 1) % corners.size()].sheet - corners[c].sheet;
        weights[firstUse[p] + c] = std::clamp(std::abs(area) / std::max(glm::dot(side, side), 1e-20f), 0.05f, 20.0f);
      }
    }
    const int rounds = m_torn ? 200 : 40;
    for (int round = 0; round < rounds; ++round) {
      open = std::max(1.0f - static_cast<float>(round + 1) / (0.6f * static_cast<float>(rounds)), 0.0f);
      for (size_t p = 0; p < m_pieces.size(); ++p) {
        const Piece &piece = m_pieces[p];
        if (!piece.laid)
          continue;
        const int count = static_cast<int>(piece.corners.size());
        glm::vec2 sum(0.0f);
        for (int c = 0; c < count; ++c) {
          const int next = (c + 1) % count;
          const glm::vec2 was = piece.corners[next].sheet - piece.corners[c].sheet;
          const glm::vec2 is = sheetOf(firstUse[p] + next) - sheetOf(firstUse[p] + c);
          sum += weights[firstUse[p] + c] * glm::vec2(was.x * is.x + was.y * is.y, was.x * is.y - was.y * is.x);
        }
        const float length = glm::length(sum);
        turned[p] = length > 1e-20f ? sum / length : glm::vec2(1.0f, 0.0f);
      }
      for (size_t p = 0; p < at.size(); ++p) {
        if (held[p])
          continue;
        glm::vec2 sum(0.0f);
        float weight = 0.0f;
        for (int use : usesOf[p]) {
          const Piece &piece = m_pieces[uses[use].piece];
          const int count = static_cast<int>(piece.corners.size()), c = uses[use].corner;
          const glm::vec2 turn = turned[uses[use].piece];
          for (int other : {(c + 1) % count, (c + count - 1) % count}) {
            const glm::vec2 was = piece.corners[c].sheet - piece.corners[other].sheet;
            const float counts = weights[firstUse[uses[use].piece] + (other == (c + 1) % count ? c : other)];
            sum += counts * (sheetOf(firstUse[uses[use].piece] + other) - apart[use] * open +
                             glm::vec2(turn.x * was.x - turn.y * was.y, turn.y * was.x + turn.x * was.y));
            weight += counts;
          }
        }
        at[p] += 1.5f * (sum / weight - at[p]);
      }
    }
    for (size_t use = 0; use < uses.size(); ++use) {
      const glm::vec2 turn = turned[uses[use].piece], off = offsets[use];
      const glm::vec2 sheet =
          at[point[use]] + glm::vec2(turn.x * off.x - turn.y * off.y, turn.y * off.x + turn.x * off.y);
      if (std::isfinite(sheet.x) && std::isfinite(sheet.y))
        cornerOf(static_cast<int>(use)).sheet = sheet;
    }
    m_first = middle;
    reach();
    for (size_t p = 0; p < m_pieces.size(); ++p) {
      Piece &piece = m_pieces[p];
      const glm::vec3 right = piece.right * turned[p].x - piece.bottom * turned[p].y;
      piece.bottom = piece.bottom * turned[p].x + piece.right * turned[p].y;
      piece.right = right;
      if (!piece.laid || piece.corners.size() == 3)
        continue;
      // From its middle, since corners along one side no longer are on one line of the paper
      Corner center = piece.corners[0];
      for (size_t c = 1; c < piece.corners.size(); ++c)
        center = between(center, piece.corners[c], 1.0f / static_cast<float>(c + 1));
      piece.corners.push_back(piece.corners[0]);
      piece.corners.insert(piece.corners.begin(), center);
    }
  }

  // What is on the paper, as triangles
  std::vector<FoldedTriangle> pieces() const {
    std::vector<FoldedTriangle> made;
    std::vector<Corner> shape;
    for (const Piece &piece : m_pieces) {
      if (!piece.painted)
        continue;
      const FoldTriangle &triangle = m_triangles[piece.triangle];
      const auto vertex = [&](const Corner &corner) {
        DecalVertex vertex{};
        vertex.position = corner.at.position;
        vertex.normal = corner.at.normal;
        vertex.uv = glm::vec2(0.5f + corner.sheet.x / (2.0f * m_half.x), 0.5f - corner.sheet.y / (2.0f * m_half.y));
        vertex.tangent = glm::vec4(piece.right, 1.0f);
        vertex.lightmapUv = corner.at.lightmapUv;
        vertex.joints = corner.at.joints;
        vertex.weights = corner.at.weights;
        return vertex;
      };
      for (size_t c = 2; c < piece.corners.size(); ++c) {
        shape = {piece.corners[0], piece.corners[c - 1], piece.corners[c]};
        for (int side = 0; side < 4 && shape.size() >= 3; ++side) {
          const int axis = side / 2;
          const float sign = side % 2 ? -1.0f : 1.0f, half = m_half[axis];
          shape = clipped(shape, [&](const Corner &corner) { return half - sign * corner.sheet[axis]; });
        }
        for (size_t k = 2; k < shape.size(); ++k) {
          if (made.size() >= kMaxOut)
            return made;
          made.push_back(
              {{vertex(shape[0]), vertex(shape[k - 1]), vertex(shape[k])}, triangle.surface, triangle.bothSides});
        }
      }
    }
    return made;
  }

  std::vector<FoldTriangle> m_triangles;
  std::vector<Piece> m_pieces;
  std::priority_queue<Step> m_steps;
  glm::vec3 m_middle{0.0f}, m_right{0.0f}, m_up{0.0f}, m_bottom{0.0f};
  glm::vec2 m_half{0.0f};
  float m_depth = 0.0f, m_radius = 0.0f;
  float m_touch = 0.0f;                // things this near touch
  float m_error = 0.0f;                // of the numbers at this size
  float m_join = 0.0f;                 // see joining
  glm::vec3 m_low{0.0f}, m_high{0.0f}; // around the triangles
  // An edge the paper may go over, whether it did or not
  struct Link {
    int one, other;
    glm::vec3 from, to;
    bool joined = false;       // by relax()
    int corners[2] = {-1, -1}; // of `one`, when joined
  };
  std::vector<Link> m_links;
  int m_first = 0;
  glm::vec3 m_start{0.0f};               // where on it
  bool m_uneven = false, m_torn = false; // see meet
};
} // namespace

glm::mat4 foldReach(const glm::mat4 &box) {
  const float radius = 0.5f * (std::hypot(glm::length(glm::vec3(box[0])), glm::length(glm::vec3(box[2]))) +
                               glm::length(glm::vec3(box[1])));
  return glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(box[3])), glm::vec3(2.0f * radius));
}

std::vector<FoldedTriangle> fold(const glm::mat4 &box, std::vector<FoldTriangle> triangles) {
  for (int column = 0; column < 4; ++column)
    for (int row = 0; row < 3; ++row)
      if (!std::isfinite(box[column][row]))
        return {};
  for (int column = 0; column < 3; ++column)
    if (!(glm::length(glm::vec3(box[column])) > 1e-5f))
      return {};
  return Sheet(box, std::move(triangles)).lay();
}
} // namespace decals
