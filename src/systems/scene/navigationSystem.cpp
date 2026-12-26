// Navigation: building the maps (navigationMap.h), paths over them, and the agents that walk them.

#include "systems/scene/navigationSystem.h"
#include "systems/scene/navigationMap.h"

#include "systems/scene/navigationMotion.h"
#include <DetourNode.h>

#include "components/characterController.h"
#include "components/transform.h"
#include "foundation/logger.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <memory>
#include <unordered_map>

namespace {
constexpr float kSnapDistance = 1.0f; // how far findPath moves an end point that is not on walkable ground
constexpr float kFarSnap = 10.0f;     // how far an agent looks for ground near a target it is too big to go to
constexpr float kSameSize = 0.001f;   // an agent this much bigger than a map's size still fits
constexpr int kMaxPathPolys = 4096;
constexpr int kMaxStraightPoints = 8192;
constexpr float kLinkApproach = 1.0f;       // seconds an agent may take to get to the very end of a link it is beside
constexpr float kStraightTolerance = 0.06f; // points of a path within this of the line between their neighbors go
constexpr float kArrivalHeight = 1.0f;      // how far above or below the target an agent may be and have arrived
constexpr float kSightLifetime = 0.5f;      // game seconds a sight check stays in the debug view

// Getting past what is in the way (see unstick)
constexpr float kStalled = 1.0f;   // seconds of wanting to walk and getting nowhere
constexpr float kProgress = 0.2f;  // the part of its speed that is getting somewhere
constexpr float kFreed = 1.5f;     // units from where it was stopped, and it is past it
constexpr float kForgets = 5.0f;   // seconds away from there, and it is all forgotten
constexpr float kMeeting = 2.5f;   // between the bodies of two who keep each other from going on
constexpr float kReached = 0.3f;   // from a point it goes by
constexpr float kLetPass = 6.0f;   // seconds it waits beside the way, at most
constexpr float kTryAgain = 2.0f;  // seconds between looking for a way when there was none
constexpr int kMostVisited = 4096; // polygons looked at in one frame, before the next agent's way waits for the next
constexpr int kSearches = 4;       // agents that look for a way in one frame; the rest do in the next ones
constexpr int kTries = 3;          // ways tried before it is stuck, though it goes on trying

float distanceToSegment(const glm::vec3 &p, const glm::vec3 &a, const glm::vec3 &b) {
  const glm::vec3 ab = b - a;
  const float length2 = glm::dot(ab, ab);
  const float t = length2 > 0.0f ? glm::clamp(glm::dot(p - a, ab) / length2, 0.0f, 1.0f) : 0.0f;
  return glm::distance(p, a + ab * t);
}
} // namespace

struct NavigationSystem::Impl {
  PhysicsSystem &physics;
  ComponentManager &components;
  // That of `agentRadius` and `agentHeight` first, then one for each of the other sizes; none when nothing is built
  std::vector<std::unique_ptr<Map>> maps;
  size_t turn = 0; // the map whose tiles are being made on the other thread, or were last

  // An agent on its way over a link: first to the link's end (not started), then across
  struct Crossing {
    Entity link = -1;
    NavLink settings;
    glm::vec3 from{0.0f}, to{0.0f};
    glm::vec3 last{0.0f}; // where the feet were put last
    bool waiting = false; // on a ladder, for a climber in its way
    bool started = false;
    float time = 0.0f, seconds = 0.0f;
  };

  // An agent something stops: see unstick
  struct Unsticking {
    glm::vec3 mark{0.0f}; // where it was `time` seconds ago
    float time = 0.0f;
    glm::vec3 place{0.0f}; // where it was stopped first
    int tries = 0, waits = 0;
    float free = 0.0f; // seconds since it was last there
    bool stuck = false;
    std::vector<glm::vec3> way; // the points to go by, before it goes on
    float wayTime = 0.0f;       // seconds left for the next of them
    Entity passing = -1;        // whom it lets by, once there
    glm::vec3 passingWay{0.0f};
  };

  // What the crowd and the game's component know of one agent. The crowd's slot is -1 until the agent is on the map.
  struct AgentRecord {
    int slot = -1;
    Map *map = nullptr; // whose crowd the slot is of
    NavAgent applied;   // the settings the crowd has
    bool hasTarget = false;
    bool active = false; // walking to the target (a target reached, or not reachable at all, ends it)
    bool unreachable = false;
    glm::vec3 wanted{0.0f}, target{0.0f}; // as it was asked for, and the ground there on the map of `size`
    NavigationAgentSize size;
    glm::vec3 velocity{0.0f};
    bool driving = false; // it wrote the character's `move` and has not zeroed it since
    AgentState state = AgentState::Idle;
    std::optional<Crossing> crossing; // out of the crowd meanwhile (slot is -1)
    bool costs = false;               // the crowd has it choosing by the ground's costs
    bool planning = false;            // and it has no whole way yet (planByCosts)
    Unsticking unsticking;
    bool onDetour() const { return !unsticking.way.empty() || unsticking.passing != -1; }
  };

  std::unordered_map<Entity, AgentRecord> agents;
  Entity planned = -1; // who planByCosts had last
  // The ways of the agents that heed the ground's costs. The crowd's own search gives up after 4096 polygons and calls
  // the target unreachable; with a road somewhere, everything else costs more than the least a way may cost, and a
  // search goes through most of a big map. This is findPath's, with room for all of it: a few polygons' worth a frame,
  // and until its turn an agent walks by what the crowd found.
  void planByCosts() {
    std::vector<Entity> waiting;
    for (auto &[entity, record] : agents) {
      if (record.slot < 0 || !record.costs || !record.active) {
        record.planning = false;
        continue;
      }
      const dtCrowdAgent &agent = *record.map->crowd->getAgent(record.slot);
      if (agent.targetState == DT_CROWDAGENT_TARGET_REQUESTING ||
          agent.targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE ||
          agent.targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH)
        record.planning = true;
      if (record.planning && agent.state == DT_CROWDAGENT_STATE_WALKING)
        waiting.push_back(entity);
    }
    if (waiting.empty())
      return;
    std::sort(waiting.begin(), waiting.end());
    std::rotate(waiting.begin(), std::upper_bound(waiting.begin(), waiting.end(), planned), waiting.end());
    int visited = 0;
    for (const Entity entity : waiting) {
      if (visited >= kMostVisited)
        break;
      AgentRecord &record = agents.at(entity);
      visited += plan(*record.map, *record.map->crowd->getEditableAgent(record.slot));
      record.planning = false;
      planned = entity;
    }
  }

  // Gives an agent its way, as dtCrowd::updateMoveRequest does; how many polygons it looked at
  static int plan(Map &map, dtCrowdAgent &agent) {
    constexpr int kMost = 255; // the crowd's corridors hold one more: the rest is planned on the way
    const dtPolyRef start = agent.corridor.getFirstPoly();
    if (!map.mesh->isValidPolyRef(start) || !map.mesh->isValidPolyRef(agent.targetRef))
      return 0; // a tile made again under it: the crowd looks after that
    dtPolyRef way[kMost];
    int count = 0;
    const dtStatus status = map.query->findPath(start, agent.targetRef, agent.npos, agent.targetPos,
                                                map.crowd->getFilter(agent.params.queryFilterType), way, &count, kMost);
    const int looked = map.query->getNodePool()->getNodeCount();
    float end[3];
    dtVcopy(end, agent.targetPos);
    if (dtStatusFailed(status) || count == 0 ||
        (way[count - 1] != agent.targetRef &&
         dtStatusFailed(map.query->closestPointOnPoly(way[count - 1], agent.targetPos, end, nullptr))))
      return looked;
    agent.corridor.setCorridor(end, way, count);
    agent.boundary.reset();
    agent.partial = dtStatusDetail(status, DT_PARTIAL_RESULT);
    agent.targetState = DT_CROWDAGENT_TARGET_VALID;
    agent.targetPathqRef = DT_PATHQ_INVALID;
    agent.targetReplan = false;
    agent.targetReplanTime = 0.0f;
    return looked;
  }

  int searches = 0; // this frame, for ways past what is in the way
  bool warnedCrowdFull = false, warnedSize = false;

  Impl(PhysicsSystem &p, ComponentManager &c) : physics(p), components(c) {}

  // Who makes the tiles that are waited for (those made behind a game's back take one thread: the rest are the game's)
  WorkerPool &workers() {
    if (!m_workers)
      m_workers = std::make_unique<WorkerPool>(WorkerPool::kForLongWork);
    return *m_workers;
  }

  void release() {
    maps.clear(); // the agents start over on the next ones
    turn = 0;
    for (auto &[entity, record] : agents) {
      record.slot = -1;
      record.map = nullptr;
    }
  }

  // The map an agent of that size walks: the smallest it fits in, or the widest when it fits in none
  Map &mapFor(const NavigationAgentSize &agent) const {
    Map *best = nullptr, *widest = maps.front().get();
    const auto smaller = [](const Map &a, const Map &b) {
      const NavigationAgentSize x = a.size(), y = b.size();
      return x.radius != y.radius ? x.radius < y.radius : x.height < y.height;
    };
    for (const std::unique_ptr<Map> &map : maps) {
      if (smaller(*widest, *map))
        widest = map.get();
      if (fits(agent, map->size()) && (!best || smaller(*map, *best)))
        best = map.get();
    }
    return best ? *best : *widest;
  }
  Map &mapFor(const std::optional<NavigationAgentSize> &agent) const { return agent ? mapFor(*agent) : *maps.front(); }
  static bool fits(const NavigationAgentSize &agent, const NavigationAgentSize &map) {
    return agent.radius <= map.radius + kSameSize && agent.height <= map.height + kSameSize;
  }

  // The ground of `map` at a point somebody gave, up to the first map's `agentHeight` over it (the middle of a body)
  bool locateOn(const Map &map, const glm::vec3 &point, Map::Located &found) const {
    const Map &first = *maps.front();
    if (&map == &first)
      return map.locate(point, kSnapDistance, false, found);
    const float snap = kSnapDistance + std::max(map.settings.agentRadius - first.settings.agentRadius, 0.0f);
    // One for narrower or lower agents has ground where the first has none, and it is that which was asked for
    if (map.settings.agentRadius < first.settings.agentRadius || map.settings.agentHeight < first.settings.agentHeight)
      return map.locate(point, snap, false, first.settings.agentHeight, found);
    // The point may be nearer to the walls than a wider agent gets, on ground of the first map.
    // From the ground itself: a tall agent looks far down, and would take the floor below for that beside the point
    Map::Located ground;
    return first.locate(point, kSnapDistance, false, ground) ? map.locate(ground.point, snap, false, snap, found)
                                                             : map.locate(point, snap, false, found);
  }

  // Where an agent sent to `point` goes. `tooBig`: it does not fit there, and that is as near as it gets
  bool findGoal(const Map &map, const glm::vec3 &point, Map::Located &goal, bool &tooBig) const {
    tooBig = false;
    if (locateOn(map, point, goal))
      return true;
    for (const std::unique_ptr<Map> &other : maps) {
      Map::Located ground;
      if (other.get() == &map || !other->locate(point, kSnapDistance, false, ground) ||
          !map.locate(ground.point, kFarSnap, false, goal))
        continue;
      tooBig = true;
      return true;
    }
    return false;
  }

  // Puts the agents of other maps that are near those of `map` in its crowd, for one step: it steers around them, and
  // does not move them (one that is not walking is left alone). Returns their slots.
  std::vector<int> addPassers(Map &map) {
    std::vector<int> passers;
    std::vector<const dtCrowdAgent *> walkers;
    if (maps.size() > 1)
      for (const auto &[entity, record] : agents)
        if (record.slot >= 0 && record.map == &map)
          walkers.push_back(map.crowd->getAgent(record.slot));
    if (walkers.empty())
      return passers;
    for (const auto &[entity, record] : agents) {
      if (record.slot < 0 || record.map == &map)
        continue;
      const dtCrowdAgent &other = *record.map->crowd->getAgent(record.slot);
      const bool close = std::any_of(walkers.begin(), walkers.end(), [&](const dtCrowdAgent *walker) {
        const float reach = walker->params.collisionQueryRange + other.params.radius;
        return dtVdist2DSqr(walker->npos, other.npos) < reach * reach;
      });
      const int slot = close ? map.crowd->addAgent(other.npos, &other.params) : -1;
      if (slot < 0)
        continue;
      dtCrowdAgent &passer = *map.crowd->getEditableAgent(slot);
      passer.state = DT_CROWDAGENT_STATE_INVALID;
      dtVcopy(passer.npos, other.npos); // not where the nearest ground of this map is
      dtVcopy(passer.vel, other.vel);
      dtVcopy(passer.dvel, other.vel);
      passers.push_back(slot);
    }
    return passers;
  }

  // The crowd just took the agent over a link (this update): which one, and from which end to which
  static void enterLink(AgentRecord &record, const dtCrowdAgent &agent, ComponentManager &components) {
    const dtNavMesh *mesh = record.map->mesh;
    // The link is the corner its way was cut at; the corners are those of this update, though it says it has none
    const auto *flags =
        std::find_if(agent.cornerFlags, agent.cornerFlags + DT_CROWDAGENT_MAX_CORNERS,
                     [](unsigned char flag) { return (flag & DT_STRAIGHTPATH_OFFMESH_CONNECTION) != 0; });
    if (flags == agent.cornerFlags + DT_CROWDAGENT_MAX_CORNERS)
      return;
    const dtPolyRef ref = agent.cornerPolys[flags - agent.cornerFlags];
    const dtOffMeshConnection *connection = mesh->getOffMeshConnectionByRef(ref);
    const dtMeshTile *tile = nullptr;
    const dtPoly *poly = nullptr;
    if (!connection || dtStatusFailed(mesh->getTileAndPolyByRef(ref, &tile, &poly)))
      return;
    const Entity entity = static_cast<Entity>(connection->userId);
    const NavLink *link = components.tryGet<NavLink>(entity);
    if (!link)
      return;
    const glm::vec3 ends[2] = {glm::make_vec3(&tile->verts[poly->verts[0] * 3]),
                               glm::make_vec3(&tile->verts[poly->verts[1] * 3])};
    const glm::vec3 landing = glm::make_vec3(agent.corridor.getPos()); // the crowd's path is past the link already
    const int to = glm::distance(landing, ends[1]) <= glm::distance(landing, ends[0]) ? 1 : 0;
    Crossing crossing;
    crossing.link = entity;
    crossing.settings = *link;
    crossing.from = ends[1 - to];
    // It lands a little past the very end: Detour does not see a link that starts within a millimeter of the agent, so
    // one sent back from there would walk off the edge
    const glm::vec3 way(ends[to].x - ends[1 - to].x, 0.0f, ends[to].z - ends[1 - to].z);
    crossing.to = ends[to] + (glm::length(way) > 0.01f ? glm::normalize(way) : glm::vec3(1.0f, 0.0f, 0.0f)) * 0.02f;
    record.crossing = crossing;
  }

private:
  std::unique_ptr<WorkerPool> m_workers; // made when first needed
};

NavigationSystem::NavigationSystem(PhysicsSystem &physicsSystem, ComponentManager &componentManager)
    : m_physics(physicsSystem), m_components(componentManager),
      m_impl(std::make_unique<Impl>(physicsSystem, componentManager)) {}

NavigationSystem::~NavigationSystem() = default;

bool NavigationSystem::build(const glm::vec3 &min, const glm::vec3 &max, const NavigationSettings &settings) {
  const auto started = std::chrono::steady_clock::now();
  m_built = false;
  m_dirty = false;
  m_lastPath.clear();
  m_impl->release();
  m_settings = settings;
  m_settings.cellSize = std::max(m_settings.cellSize, 0.02f);
  m_settings.agentRadius = std::max(m_settings.agentRadius, 0.0f);
  m_settings.agentHeight = std::max(m_settings.agentHeight, 0.1f);
  m_settings.minRegionArea = std::max(m_settings.minRegionArea, 0.0f);
  const glm::vec3 low = glm::min(min, max), high = glm::max(min, max);
  m_min = low;
  m_max = high;
  const glm::vec3 size = m_max - m_min;
  if (!std::isfinite(size.x) || !std::isfinite(size.y) || !std::isfinite(size.z) || !std::isfinite(m_min.x) ||
      !std::isfinite(m_min.y) || !std::isfinite(m_min.z)) {
    LOG_W("[Navigation] Not building: the bounds are not finite numbers");
    return false;
  }
  if (size.x <= 0.0f || size.z <= 0.0f) {
    LOG_W("[Navigation] Not building: the bounds are empty (%.2f x %.2f units on the ground)", size.x, size.z);
    return false;
  }
  // The sizes to make a map for, each once
  std::vector<NavigationAgentSize> sizes = {{m_settings.agentRadius, m_settings.agentHeight}};
  for (const NavigationAgentSize &each : m_settings.sizes) {
    if (!std::isfinite(each.radius + each.height) || each.radius < 0.0f || each.height <= 0.0f) {
      LOG_W("[Navigation] Not building: no agent has a radius of %g and a height of %g", each.radius, each.height);
      return false;
    }
    if (std::find(sizes.begin(), sizes.end(), each) == sizes.end())
      sizes.push_back(each);
  }

  std::vector<std::unique_ptr<Map>> maps;
  for (const NavigationAgentSize &each : sizes) {
    maps.push_back(std::make_unique<Map>(m_physics, m_components));
    Map &map = *maps.back();
    NavigationSettings own = m_settings;
    own.agentRadius = each.radius;
    own.agentHeight = each.height;
    if (!map.setup(own, m_min, m_max)) {
      const double tiles = std::ceil(static_cast<double>(size.x) / map.tileWorld) *
                           std::ceil(static_cast<double>(size.z) / map.tileWorld);
      LOG_W("[Navigation] Not building: the bounds hold %.0f tiles of %.1f units (at most %d); use a smaller area or a "
            "bigger cell size",
            tiles, map.tileWorld, kMaxTiles);
      return false;
    }
    if (map.walkableRadius > kMaxRadiusVoxels) {
      LOG_W("[Navigation] Not building: an agent of radius %g is too wide for a cell size of %g", each.radius,
            m_settings.cellSize);
      return false;
    }
  }

  m_physics.syncBodies(); // a map built in a game's first frame should see the level
  for (const std::unique_ptr<Map> &each : maps) {
    Map &map = *each;
    const bool first = &each == &maps.front();
    if (!map.createMesh()) {
      LOG_W("[Navigation] Not building: the navigation mesh could not be allocated");
      return false;
    }
    map.syncLinks();
    map.syncAreas();
    map.pending.clear(); // all of them are made now
    std::vector<std::pair<int, int>> tiles;
    for (int tz = 0; tz < map.tilesZ; ++tz)
      for (int tx = 0; tx < map.tilesX; ++tx)
        tiles.emplace_back(tx, tz);
    const size_t withGeometry = map.buildTiles(tiles, m_impl->workers());
    if (map.polygonCount() == 0) {
      const char *why =
          withGeometry == 0 ? "no static or kinematic bodies" : "every surface is too steep, narrow or low";
      if (first) {
        LOG_W("[Navigation] Not building: nothing to walk on in the bounds (%s)", why);
        return false;
      }
      LOG_W("[Navigation] An agent of radius %g and height %g has nothing to walk on in the bounds (%s)",
            map.settings.agentRadius, map.settings.agentHeight, why);
    }
    map.markIslands();
    if (map.settleLinks())
      map.buildPending(m_impl->workers());
  }
  m_impl->maps = std::move(maps);
  m_impl->warnedSize = false;
  m_built = true;
  m_buildMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
  return true;
}

bool NavigationSystem::buildFromScene(const NavigationSettings &settings) {
  m_physics.syncBodies();
  glm::vec3 min, max;
  if (!m_physics.getStaticBounds(min, max)) {
    LOG_W("[Navigation] Not building: the scene has no static bodies to take the bounds from");
    return false;
  }
  return build(min, max, settings);
}

bool NavigationSystem::rebuild(const glm::vec3 &min, const glm::vec3 &max) {
  bool any = false;
  for (const std::unique_ptr<Map> &map : m_impl->maps) {
    const std::vector<std::pair<int, int>> tiles = map->tilesTouching(min, max);
    if (tiles.empty())
      continue;
    if (!any)
      m_physics.syncBodies();
    any = true;
    map->syncLinks();
    map->syncAreas();
    map->finishTiles(true); // they are of before the change: in first, so the ones made now stay
    map->buildTiles(tiles, m_impl->workers());
    map->markIslands();
    map->settleLinks(); // (update makes their tiles)
  }
  if (any)
    m_lastPath.clear();
  return any;
}

bool NavigationSystem::queueRebuild(const glm::vec3 &min, const glm::vec3 &max) {
  bool any = false;
  for (const std::unique_ptr<Map> &map : m_impl->maps)
    for (const auto &tile : map->tilesTouching(min, max)) {
      map->queueTile(tile);
      any = true;
    }
  return any;
}

size_t NavigationSystem::pendingTiles() const {
  size_t count = 0;
  for (const std::unique_ptr<Map> &map : m_impl->maps)
    count += map->pending.size() + map->makingCount;
  return count;
}

void NavigationSystem::update(bool inBackground) {
  if (m_dirty && m_built) {
    build(m_min, m_max, m_settings); // all of it: the tiles waiting are made by this
    return;
  }
  if (!m_built)
    return;
  syncChanges();
  // One map at a time (taking the triangles for the tiles is this thread's work), and after each batch it is the next
  // one's turn: with a level that keeps changing, the first would never be done and the others never begin
  const std::vector<std::unique_ptr<Map>> &maps = m_impl->maps;
  size_t &turn = m_impl->turn;
  if (inBackground && maps[turn]->making.valid()) {
    maps[turn]->finishTiles(false);
    if (maps[turn]->making.valid())
      return;
    if (!maps[turn]->pending.empty())
      turn = (turn + 1) % maps.size();
    else
      updateTiles(*maps[turn], inBackground); // its last ones: they are put together with the rest
  }
  for (size_t i = 0; i < maps.size(); ++i) {
    const size_t index = (turn + i) % maps.size();
    if ((!maps[index]->pending.empty() || maps[index]->makingCount > 0) && !updateTiles(*maps[index], inBackground)) {
      turn = index;
      return;
    }
  }
}

bool NavigationSystem::updateTiles(Map &map, bool inBackground) {
  // The islands are judged over the whole map, once the last tile is in
  map.finishTiles(!inBackground);
  if (map.making.valid())
    return false;
  if (!map.pending.empty())
    m_physics.syncBodies();
  if (inBackground && !map.pending.empty()) {
    // A few at a time: few enough that what moves in the level meanwhile is seen by most of them
    constexpr size_t kTogether = 8;
    map.makingCount = std::min(map.pending.size(), kTogether);
    std::vector<Map::TileInput> inputs;
    for (size_t i = 0; i < map.makingCount; ++i)
      inputs.push_back(map.collectTile(map.pending[i].first, map.pending[i].second));
    map.pending.erase(map.pending.begin(), map.pending.begin() + static_cast<std::ptrdiff_t>(map.makingCount));
    map.making = std::async(std::launch::async, [with = Map::TileSettings(map), inputs = std::move(inputs)]() mutable {
      std::vector<Map::TileData> tiles;
      for (Map::TileInput &input : inputs)
        tiles.push_back(Map::makeTile(with, std::move(input)));
      return tiles;
    });
    return false;
  }
  map.buildPending(m_impl->workers());
  if (map.settleLinks() && !inBackground) // in the background they are the next frames' work
    map.buildPending(m_impl->workers());
  m_lastPath.clear();
  return true;
}

void NavigationSystem::clear() {
  cancelLinks();
  m_impl->agents.clear(); // for a scene that replaces the level: its agents are other entities
  m_sights.clear();
  m_built = false;
  m_dirty = false;
  m_lastPath.clear();
  m_impl->release();
}

std::optional<NavigationAgentSize> NavigationSystem::mapSizeFor(const NavigationAgentSize &agent) const {
  return m_built ? std::optional(m_impl->mapFor(agent).size()) : std::nullopt;
}

bool NavigationSystem::isWalkable(const glm::vec3 &point, const std::optional<NavigationAgentSize> &size) const {
  if (!m_built)
    return false;
  Map::Located found;
  return m_impl->mapFor(size).locate(point, 0.01f, true, found);
}

std::optional<glm::vec3> NavigationSystem::getNearestWalkable(const glm::vec3 &point, float maxDistance,
                                                              const std::optional<NavigationAgentSize> &size) const {
  if (!m_built)
    return std::nullopt;
  Map::Located found;
  if (!m_impl->mapFor(size).locate(point, std::max(maxDistance, 0.01f), false, found))
    return std::nullopt;
  return found.point;
}

std::vector<glm::vec3> NavigationSystem::findPath(const glm::vec3 &from, const glm::vec3 &to,
                                                  const std::optional<NavigationAgentSize> &size) {
  m_lastPath.clear();
  if (!m_built)
    return m_lastPath;
  const Map &map = m_impl->mapFor(size);
  Map::Located start, goal;
  if (!m_impl->locateOn(map, from, start) || !m_impl->locateOn(map, to, goal))
    return m_lastPath;

  dtPolyRef corridor[kMaxPathPolys];
  int corridorSize = 0;
  const dtStatus status =
      map.query->findPath(start.ref, goal.ref, glm::value_ptr(start.point), glm::value_ptr(goal.point), &map.filter,
                          corridor, &corridorSize, kMaxPathPolys);
  if (dtStatusFailed(status) || corridorSize == 0 || corridor[corridorSize - 1] != goal.ref)
    return m_lastPath; // unreachable: never a part of the way

  std::vector<float> points(static_cast<size_t>(kMaxStraightPoints) * 3);
  std::vector<unsigned char> flags(kMaxStraightPoints);
  std::vector<dtPolyRef> refs(kMaxStraightPoints);
  int count = 0;
  map.query->findStraightPath(glm::value_ptr(start.point), glm::value_ptr(goal.point), corridor, corridorSize,
                              points.data(), flags.data(), refs.data(), &count, kMaxStraightPoints,
                              DT_STRAIGHTPATH_ALL_CROSSINGS);
  if (count == 0)
    return m_lastPath;

  // Between two points the path runs inside one polygon (every crossing is a point): its height there is the detail
  // mesh's, which a straight line from end to end misses over a step or a bump. Sampled a voxel apart.
  std::vector<glm::vec3> path;
  path.reserve(static_cast<size_t>(count));
  const auto pointAt = [&](int i) {
    return glm::vec3(points[static_cast<size_t>(i) * 3], points[static_cast<size_t>(i) * 3 + 1],
                     points[static_cast<size_t>(i) * 3 + 2]);
  };
  path.push_back(pointAt(0));
  std::vector<size_t> linkEnds; // points that stay whatever the simplification below makes of the way around them
  for (int i = 1; i < count; ++i) {
    const glm::vec3 previous = path.back(), next = pointAt(i);
    const dtPolyRef inside = refs[static_cast<size_t>(i - 1)];
    if (flags[static_cast<size_t>(i - 1)] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) {
      linkEnds.insert(linkEnds.end(), {path.size() - 1, path.size()});
      path.push_back(next);
      continue;
    }
    const int samples = static_cast<int>(
        std::floor(glm::distance(glm::vec2(previous.x, previous.z), glm::vec2(next.x, next.z)) / map.voxel));
    for (int s = 1; s < samples && inside; ++s) {
      glm::vec3 sample = glm::mix(previous, next, static_cast<float>(s) / static_cast<float>(samples));
      float closest[3];
      bool over = false;
      if (dtStatusSucceed(map.query->closestPointOnPoly(inside, glm::value_ptr(sample), closest, &over)) && over)
        sample.y = closest[1];
      path.push_back(sample);
    }
    path.push_back(next);
  }

  // Douglas-Peucker in 3D: what lies on the line between the points kept (flat or on a plane slope) is not needed
  std::vector<uint8_t> keep(path.size(), 0);
  keep.front() = keep.back() = 1;
  linkEnds.push_back(path.size() - 1);
  std::vector<std::pair<size_t, size_t>> ranges;
  size_t begin = 0;
  for (const size_t end : linkEnds) {
    keep[end] = 1;
    ranges.push_back({begin, end});
    begin = end;
  }
  while (!ranges.empty()) {
    const auto [first, last] = ranges.back();
    ranges.pop_back();
    float worst = kStraightTolerance;
    size_t at = 0;
    for (size_t i = first + 1; i < last; ++i) {
      const float d = distanceToSegment(path[i], path[first], path[last]);
      if (d > worst) {
        worst = d;
        at = i;
      }
    }
    if (at == 0)
      continue;
    keep[at] = 1;
    ranges.push_back({first, at});
    ranges.push_back({at, last});
  }
  for (size_t i = 0; i < path.size(); ++i)
    if (keep[i])
      m_lastPath.push_back(path[i]);
  return m_lastPath;
}

void NavigationSystem::forEachPolygon(const glm::vec3 &center, float radius,
                                      const std::function<void(const glm::vec3 *corners, int count, float cost)> &visit,
                                      const std::optional<NavigationAgentSize> &size) const {
  if (!m_built)
    return;
  const Map &map = m_impl->mapFor(size);
  const dtNavMesh &mesh = *map.mesh;
  glm::vec3 corners[DT_VERTS_PER_POLYGON];
  for (int i = 0; i < mesh.getMaxTiles(); ++i) {
    const dtMeshTile *tile = mesh.getTile(i);
    if (!tile || !tile->header)
      continue;
    const dtMeshHeader &header = *tile->header;
    // Whole tiles away are skipped by their box
    const float nearX = std::max({header.bmin[0] - center.x, 0.0f, center.x - header.bmax[0]});
    const float nearZ = std::max({header.bmin[2] - center.z, 0.0f, center.z - header.bmax[2]});
    if (nearX * nearX + nearZ * nearZ > radius * radius)
      continue;
    for (int p = 0; p < header.polyCount; ++p) {
      const dtPoly &poly = tile->polys[p];
      if (!(poly.flags & kFlagWalk) || poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
        continue;
      float lowX = 1e30f, highX = -1e30f, lowZ = 1e30f, highZ = -1e30f;
      for (int v = 0; v < poly.vertCount; ++v) {
        const float *c = &tile->verts[poly.verts[v] * 3];
        corners[v] = glm::vec3(c[0], c[1], c[2]);
        lowX = std::min(lowX, c[0]);
        highX = std::max(highX, c[0]);
        lowZ = std::min(lowZ, c[2]);
        highZ = std::max(highZ, c[2]);
      }
      const float dx = std::max({lowX - center.x, 0.0f, center.x - highX});
      const float dz = std::max({lowZ - center.z, 0.0f, center.z - highZ});
      if (dx * dx + dz * dz <= radius * radius)
        visit(corners, poly.vertCount, map.costs[poly.getArea()]);
    }
  }
}

// ---- Agents ----

namespace {
dtCrowdAgentParams crowdParams(const NavAgent &agent, bool costs) {
  dtCrowdAgentParams params{};
  params.radius = std::max(agent.radius, 0.05f);
  params.height = std::max(agent.height, 0.1f);
  params.maxAcceleration = std::max(agent.maxAcceleration, 0.1f);
  params.maxSpeed = std::max(agent.maxSpeed, 0.0f);
  // Detour's own numbers are for a person's radius. The range of a wide agent goes as far past its sides as a person's,
  // not 14 units for a troll; and as it slows down from farther away (twice its radius), the same push would hold it
  // farther from its target, never to arrive.
  constexpr float kPerson = 0.35f;
  params.collisionQueryRange = std::min(params.radius * 12.0f, params.radius + kPerson * 11.0f); // (see seeAsFar)
  params.pathOptimizationRange = params.radius * 30.0f;
  params.separationWeight = std::max(agent.separation, 0.0f) * std::min(kPerson / params.radius, 1.0f);
  params.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_TOPO;
  if (!costs) // it makes the way straight wherever the next corners are in sight, straight through the mud too
    params.updateFlags |= DT_CROWD_OPTIMIZE_VIS;
  if (agent.avoidance != AgentAvoidance::Off)
    params.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE;
  if (agent.separation > 0.0f)
    params.updateFlags |= DT_CROWD_SEPARATION;
  params.obstacleAvoidanceType = static_cast<unsigned char>(agent.avoidance);
  params.queryFilterType =
      static_cast<unsigned char>((agent.useLinks ? 0 : kFilterNoLinks) | (agent.heedCosts ? 0 : kFilterNoCosts));
  return params;
}

// The range is between the middles of the two: an agent has to see the widest one there is before they touch
void seeAsFar(dtCrowdAgentParams &params, float widest) {
  constexpr float kRoom = 1.0f;
  params.collisionQueryRange = std::max(params.collisionQueryRange, params.radius + widest + kRoom);
}

glm::vec3 toGlm(const float *v) { return glm::vec3(v[0], v[1], v[2]); }

float horizontalDistance(const glm::vec3 &a, const glm::vec3 &b) {
  return glm::distance(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z));
}

void faceAlong(const NavAgent &settings, Transform &transform, const glm::vec3 &velocity, float deltaTime) {
  if (settings.faceMovement && glm::length(glm::vec2(velocity.x, velocity.z)) > 0.15f)
    turnToward(transform, velocity, settings.turnSpeed * deltaTime);
}
} // namespace

// ---- Links ----

void NavigationSystem::syncChanges() {
  for (const std::unique_ptr<Map> &map : m_impl->maps) {
    map->syncLinks();
    map->syncAreas();
  }
}

bool NavigationSystem::isLinkConnected(Entity link) const {
  return m_built && m_impl->maps.front()->isLinkConnected(link);
}

Entity NavigationSystem::agentLink(Entity entity) const {
  if (const auto climber = m_climbers.find(entity); climber != m_climbers.end())
    return climber->second.link;
  const auto it = m_impl->agents.find(entity);
  return it != m_impl->agents.end() && it->second.crossing && it->second.crossing->started ? it->second.crossing->link
                                                                                           : -1;
}

std::vector<Entity> NavigationSystem::agentsOn(Entity link) const {
  std::vector<Entity> on;
  for (const auto &[entity, record] : m_impl->agents)
    if (record.crossing && record.crossing->started && record.crossing->link == link)
      on.push_back(entity);
  return on;
}

std::optional<LadderPlace> NavigationSystem::agentClimbing(Entity entity) const {
  const auto it = m_impl->agents.find(entity);
  if (it == m_impl->agents.end() || !it->second.crossing || !it->second.crossing->started ||
      it->second.crossing->settings.type != NavLinkType::Climb || !m_components.has<Transform>(entity))
    return std::nullopt;
  const Impl::Crossing &crossing = *it->second.crossing;
  const LadderWay ladder(crossing.settings, crossing.from, crossing.to);
  const Transform &transform = m_components.get<Transform>(entity);
  const float at = ladder.nearest(
      transform.position - characterAboveFeet(m_components.tryGet<CharacterController>(entity), transform.scale));
  const float speed = crossing.settings.manual || crossing.waiting ? 0.0f : ladder.length / crossing.seconds;
  return LadderPlace{std::min(at, ladder.climb), ladder.climb, crossing.from.y <= crossing.to.y ? speed : -speed,
                     at > ladder.climb};
}

bool NavigationSystem::finishLink(Entity entity) { return letGo(entity) || endCrossing(entity); }

bool NavigationSystem::endCrossing(Entity entity) {
  const auto it = m_impl->agents.find(entity);
  if (it == m_impl->agents.end() || !it->second.crossing || !it->second.crossing->started)
    return false;
  std::optional<Impl::Crossing> &crossing = it->second.crossing;
  m_physics.setCharacterCarried(entity, false);
  m_linkEvents.push_back({entity, crossing->link, false});
  crossing.reset();
  return true;
}

void NavigationSystem::cancelLinks() {
  for (auto &[entity, record] : m_impl->agents) {
    if (record.crossing)
      m_physics.setCharacterCarried(entity, false);
    record.crossing.reset();
  }
  for (const auto &[entity, climber] : m_climbers)
    m_physics.setCharacterCarried(entity, false);
  m_climbers.clear();
  m_linkEvents.clear();
}

// One frame of an agent's way over a link: to its end, then across
void NavigationSystem::crossLink(Entity entity, float deltaTime) {
  Impl::AgentRecord &record = m_impl->agents.at(entity);
  Impl::Crossing &crossing = *record.crossing;
  const NavAgent &settings = m_impl->components.get<NavAgent>(entity);
  Transform &transform = m_impl->components.get<Transform>(entity);
  CharacterController *character = m_impl->components.tryGet<CharacterController>(entity);
  const glm::vec3 up = characterAboveFeet(character, transform.scale);
  const glm::vec3 feet = transform.position - up;
  const auto standStill = [&] {
    if (character && record.driving)
      character->move = glm::vec3(0.0f);
    record.driving = false;
    record.velocity = glm::vec3(0.0f);
  };
  if (character && !m_physics.isCharacterEnabled(entity)) { // it fell limp: the ragdoll has it
    standStill();
    if (!finishLink(entity))
      record.crossing.reset();
    return;
  }

  // Over a Walk link it is still on its feet: its animation goes on as on the ground
  const auto carry = [&](const glm::vec3 &velocity) {
    m_physics.setCharacterCarried(
        entity, true, crossing.settings.type == NavLinkType::Walk ? std::optional<glm::vec3>(velocity) : std::nullopt);
  };

  crossing.time += deltaTime;
  if (!crossing.started) {
    if (!record.active) { // told to stop before it left the ground
      standStill();
      record.crossing.reset();
      return;
    }
    const float speed = std::max(settings.maxSpeed, 0.1f);
    glm::vec3 way = crossing.from - feet;
    way.y = 0.0f;
    const float left = glm::length(way);
    const bool there = left <= std::max(speed * deltaTime, 0.05f);
    // Something is in its way, or it was moved: the crowd has it again and plans anew, back here if this is the way.
    // (It gets here within the crowd's trigger distance, 2.25 radii.)
    if (!there && (crossing.time >= kLinkApproach || left > settings.radius * 2.25f + kAgentTeleport)) {
      standStill();
      record.crossing.reset();
      return;
    }
    if (!there) {
      record.velocity = way / left * speed;
      if (character) {
        character->move = record.velocity;
        record.driving = true;
      } else {
        transform.position += record.velocity * deltaTime;
      }
      faceAlong(settings, transform, record.velocity, deltaTime);
      return;
    }
    standStill();
    crossing.started = true;
    crossing.from = crossing.last = feet;
    crossing.time = 0.0f;
    crossing.seconds = navLinkSeconds(crossing.settings, feet, crossing.to, settings.maxSpeed);
    carry(glm::vec3(0.0f)); // a manual one too: the script places it, nothing pulls it down
    m_linkEvents.push_back({entity, crossing.link, true});
    return;
  }
  if (crossing.settings.manual) {
    record.velocity = (feet - crossing.last) / deltaTime;
    carry(record.velocity);
    record.velocity.y = 0.0f;
    crossing.last = feet;
    return;
  }
  if (glm::distance(feet, crossing.last) > kAgentTeleport) { // put somewhere else by the game
    finishLink(entity);
    return;
  }
  const float part = std::min(crossing.time / crossing.seconds, 1.0f);
  const glm::vec3 next = navLinkPoint(crossing.settings, crossing.from, crossing.to, part);
  if (crossing.settings.type == NavLinkType::Climb) {
    const LadderWay ladder(crossing.settings, crossing.from, crossing.to);
    if (settings.faceMovement)
      turnToward(transform, ladder.top - ladder.bottom, settings.turnSpeed * deltaTime);
    crossing.waiting = climberInTheWay(entity, crossing.link, ladder, ladder.nearest(feet), ladder.nearest(next), true);
    if (crossing.waiting) {
      crossing.time -= deltaTime; // it waits below, or above
      record.velocity = glm::vec3(0.0f);
      return;
    }
  }
  crossing.last = next;
  transform.position = crossing.last + up;
  record.velocity = (crossing.to - crossing.from) / crossing.seconds;
  carry(record.velocity);
  record.velocity.y = 0.0f;
  if (crossing.settings.type != NavLinkType::Climb)
    faceAlong(settings, transform, record.velocity, deltaTime);
  if (part >= 1.0f)
    finishLink(entity);
}

// One frame of an agent that wants to walk: is it getting anywhere, and if not, what then
void NavigationSystem::unstick(Entity entity, float deltaTime) {
  Impl &impl = *m_impl;
  Impl::AgentRecord &record = impl.agents.at(entity);
  Impl::Unsticking &state = record.unsticking;
  const NavAgent &settings = impl.components.get<NavAgent>(entity);
  const Transform &transform = impl.components.get<Transform>(entity);
  const CharacterController *character = impl.components.tryGet<CharacterController>(entity);
  Map &map = *record.map;
  const dtCrowdAgent &agent = *map.crowd->getAgent(record.slot);
  const glm::vec3 at = toGlm(agent.npos);

  const auto send = [&](const glm::vec3 &point) {
    Map::Located goal;
    if (map.locate(point, kSnapDistance, false, goal))
      map.crowd->requestMoveTarget(record.slot, goal.ref, glm::value_ptr(goal.point));
  };
  const auto begin = [&](const glm::vec3 &point) {
    state.wayTime = horizontalDistance(at, point) / std::max(settings.maxSpeed, 0.1f) * 2.0f + 1.0f;
    send(point);
  };
  const auto goOn = [&] {
    state.way.clear();
    state.passing = -1;
    state.mark = at;
    state.time = 0.0f;
    send(record.target);
  };
  if (!settings.unstick) {
    if (record.onDetour())
      goOn();
    state = {};
    return;
  }

  if (!state.way.empty()) {
    state.wayTime -= deltaTime;
    if (horizontalDistance(at, state.way.front()) <= kReached) {
      state.way.erase(state.way.begin());
      if (!state.way.empty())
        begin(state.way.front());
      else if (state.passing != -1)
        state.wayTime = kLetPass;
      else
        goOn();
    } else if (state.wayTime <= 0.0f) {
      goOn(); // that way is no good either
    }
    return;
  }
  if (state.passing != -1) { // beside the way of somebody, until it is by
    state.wayTime -= deltaTime;
    const auto other = impl.agents.find(state.passing);
    const Transform *there = impl.components.tryGet<Transform>(state.passing);
    const NavAgent *they = impl.components.tryGet<NavAgent>(state.passing);
    if (state.wayTime <= 0.0f || other == impl.agents.end() || !there || !they || !other->second.active ||
        glm::dot(there->position - at, state.passingWay) > settings.radius + they->radius)
      goOn();
    return;
  }

  if (agent.targetState != DT_CROWDAGENT_TARGET_VALID && agent.targetState != DT_CROWDAGENT_TARGET_FAILED)
    return; // its way is being worked out, over a few frames when it is a long one

  // Away from where it was stopped it is stuck no more; but it may be back in a moment, with the same in its way
  if (state.tries > 0 || state.waits > 0) {
    if (horizontalDistance(at, state.place) <= kFreed) {
      state.free = 0.0f;
    } else {
      state.stuck = false;
      state.free += deltaTime;
      if (state.free > kForgets)
        state = {};
    }
  }
  const float left =
      std::min(horizontalDistance(at, record.target), horizontalDistance(at, toGlm(agent.corridor.getTarget())));
  const bool walks = settings.maxSpeed > 0.05f && agent.targetState == DT_CROWDAGENT_TARGET_VALID &&
                     (!character || (character->onGround && m_physics.isCharacterEnabled(entity)));
  // Beside its target it is as good as there, whoever stands on it
  if (!walks || left <= settings.stoppingDistance + settings.radius * 2.0f + 0.5f) {
    state = {};
    state.mark = at;
    return;
  }
  const float enough =
      std::min(settings.maxSpeed * kProgress * kStalled, settings.maxAcceleration * 0.25f * kStalled * kStalled);
  state.time += deltaTime;
  if (state.time < 0.0f)
    return; // it looked for a way just now
  if (state.time <= deltaTime || horizontalDistance(at, state.mark) >= enough) {
    state.mark = at;
    state.time = deltaTime;
    return;
  }
  if (state.time < kStalled || impl.searches >= kSearches)
    return;
  ++impl.searches;
  state.time = 0.0f;
  state.mark = at;
  if (state.free > 0.0f) // another place
    state.tries = state.waits = 0;
  if (state.tries == 0 && state.waits == 0) {
    state.place = at;
    state.free = 0.0f;
  }

  const glm::vec3 next = agent.ncorners > 0 ? toGlm(agent.cornerVerts) : record.target;
  const glm::vec3 onward =
      agent.ncorners > 0 ? toGlm(&agent.cornerVerts[static_cast<size_t>(agent.ncorners - 1) * 3]) : next;
  glm::vec3 forward(next.x - at.x, 0.0f, next.z - at.z);
  if (glm::length(forward) < 0.05f)
    forward = glm::vec3(agent.dvel[0], 0.0f, agent.dvel[2]);
  if (glm::length(forward) < 1e-3f)
    return;
  forward = glm::normalize(forward);

  Map::Walker walker;
  walker.entity = entity;
  walker.feet = at;
  walker.radius = settings.radius;
  walker.height = settings.height;
  walker.layers = m_physics.withoutRagdolls();
  if (character) {
    const glm::vec3 scale = glm::abs(transform.scale);
    walker.radius = character->radius * std::max(scale.x, scale.z);
    walker.height = character->height * scale.y;
    walker.layers &= m_physics.layersStopping(character->layer);
  }
  // What a script or a file gave it may be no size at all
  const auto usable = [](float value, float least) { return std::isfinite(value) ? std::max(value, least) : least; };
  walker.radius = usable(walker.radius, 0.05f);
  walker.height = usable(walker.height, 0.1f);

  // Another agent right before it? They slow each other down well before they touch
  Entity before = -1;
  float nearest = std::numeric_limits<float>::max();
  for (const auto &[other, theirs] : impl.agents) {
    const Transform *there = impl.components.tryGet<Transform>(other);
    const NavAgent *they = impl.components.tryGet<NavAgent>(other);
    if (other == entity || !there || !they)
      continue;
    const glm::vec3 to(there->position.x - transform.position.x, 0.0f, there->position.z - transform.position.z);
    const float distance = glm::length(to);
    if (distance < nearest && distance < settings.radius + they->radius + kMeeting &&
        std::abs(there->position.y - transform.position.y) < std::max(settings.height, they->height) &&
        glm::dot(to, forward) > distance * 0.3f) {
      nearest = distance;
      before = other;
    }
  }
  if (before != -1 && nearest > settings.radius + impl.components.get<NavAgent>(before).radius + 0.6f) {
    // With something between them, that is what stops it
    const glm::vec3 there = impl.components.get<Transform>(before).position;
    const glm::vec3 to(there.x - at.x, 0.0f, there.z - at.z);
    const float room = nearest - walker.radius - impl.components.get<NavAgent>(before).radius - 0.2f;
    if (!map.clearTo(walker, at, at + glm::normalize(to) * room))
      before = -1;
  }
  bool comes = false; // the other way, toward it
  if (before != -1) {
    const Impl::AgentRecord &other = impl.agents.at(before);
    const NavAgent &theirs = impl.components.get<NavAgent>(before);
    // They go to the same place, or are there: it waits, as one does in a crowd
    if (other.hasTarget && horizontalDistance(other.target, record.target) < settings.radius + theirs.radius +
                                                                                 settings.stoppingDistance +
                                                                                 theirs.stoppingDistance + 1.0f)
      return;
    if (other.crossing || other.onDetour())
      return; // it is getting out of the way
    glm::vec3 theirWay = other.target - at;
    if (other.slot >= 0 && other.map->crowd->getAgent(other.slot)->ncorners > 0)
      theirWay = toGlm(other.map->crowd->getAgent(other.slot)->cornerVerts) -
                 toGlm(other.map->crowd->getAgent(other.slot)->npos);
    comes = other.active && glm::dot(theirWay, forward) < 0.0f;
    if (other.active && !comes && !other.unsticking.stuck && theirs.unstick)
      return; // a line of them
  }

  std::vector<glm::vec3> way = map.wayAround(walker, forward, next, onward, state.tries % 2 == 1);
  if (way.empty() && comes) {
    // One of the two makes room: the one that came later, unless the other never would or has not for a while
    const NavAgent &theirs = impl.components.get<NavAgent>(before);
    if (theirs.unstick && entity < before && ++state.waits < 3)
      return;
    way = map.wayAside(walker, forward, theirs.radius);
    if (!way.empty()) {
      state.passing = before;
      state.passingWay = -forward;
    }
  }
  if (++state.tries > kTries || way.empty())
    state.stuck = true;
  if (way.empty()) {
    state.time = kStalled - kTryAgain;
    return;
  }
  state.way = std::move(way);
  begin(state.way.front());
}

void NavigationSystem::updateAgents(float deltaTime) {
  Impl &impl = *m_impl;
  ComponentManager &components = impl.components;
  const auto started = std::chrono::steady_clock::now();
  m_agentTime += std::max(deltaTime, 0.0f);
  impl.searches = 0;
  if (deltaTime > 0.0f)
    updateClimbers(deltaTime);

  // Agents that lost their entity or component leave the crowd; new ones get a record
  for (auto it = impl.agents.begin(); it != impl.agents.end();) {
    if (components.has<NavAgent>(it->first) && components.has<Transform>(it->first)) {
      ++it;
      continue;
    }
    if (it->second.slot >= 0)
      it->second.map->crowd->removeAgent(it->second.slot);
    endCrossing(it->first);
    if (CharacterController *character = components.tryGet<CharacterController>(it->first);
        character && it->second.driving)
      character->move = glm::vec3(0.0f);
    it = impl.agents.erase(it);
  }
  components.forEachComponent<NavAgent>([&](Entity entity, NavAgent &) {
    if (components.has<Transform>(entity))
      impl.agents.try_emplace(entity);
  });
  // Those on a link go on whatever becomes of the map
  if (deltaTime > 0.0f)
    for (auto &[entity, record] : impl.agents)
      if (record.crossing)
        crossLink(entity, deltaTime);
  if (!m_built) {
    m_agentMs = 0.0f;
    return;
  }

  size_t placed = agentCount();
  // Where the bodies are now (after last frame's physics) is where the agents are: the crowd's own step only decides
  // the velocity
  for (auto &[entity, record] : impl.agents) {
    const NavAgent &settings = components.get<NavAgent>(entity);
    const Transform &transform = components.get<Transform>(entity);
    if (record.crossing)
      continue;
    const glm::vec3 feet =
        transform.position - characterAboveFeet(components.tryGet<CharacterController>(entity), transform.scale);
    const NavigationAgentSize size{settings.radius, settings.height};
    Map &map = impl.mapFor(size);
    dtCrowd &crowd = *map.crowd;
    if (record.slot >= 0 && record.map != &map) { // it grew, or shrank: it goes on on another map
      record.map->crowd->removeAgent(record.slot);
      record.slot = -1;
      --placed;
    }
    if (!(record.size == map.size())) {
      record.size = map.size();
      Map::Located goal;
      bool tooBig = false;
      if (record.active) {
        record.active = impl.findGoal(map, record.wanted, goal, tooBig); // else there is nowhere to go at this size
        record.unreachable = tooBig || !record.active;
        if (record.active)
          record.target = goal.point;
        else if (record.slot >= 0)
          crowd.resetMoveTarget(record.slot);
      }
    }
    if (record.slot >= 0) {
      dtCrowdAgent *agent = crowd.getEditableAgent(record.slot);
      if (glm::distance(toGlm(agent->npos), feet) > kAgentTeleport) {
        crowd.removeAgent(record.slot); // moved by the game, or fell to another floor: placed again below
        record.slot = -1;
        --placed;
      } else {
        const bool costs = settings.heedCosts && map.hasCosts();
        if (!(record.applied == settings) || record.costs != costs) {
          const dtCrowdAgentParams params = crowdParams(settings, costs);
          crowd.updateAgentParameters(record.slot, &params);
          record.applied = settings;
          record.costs = costs;
        }
        agent->corridor.movePosition(glm::value_ptr(feet), map.query, crowd.getFilter(agent->params.queryFilterType));
        dtVcopy(agent->npos, agent->corridor.getPos());
        // What the body really did (a wall stops it) is the velocity the crowd goes on from
        if (const CharacterController *character = components.tryGet<CharacterController>(entity))
          dtVset(agent->vel, character->velocity.x, 0.0f, character->velocity.z);
      }
    }
    if (record.slot < 0) {
      const dtCrowdAgentParams params = crowdParams(settings, settings.heedCosts && map.hasCosts());
      const int slot = placed < kMaxAgents ? crowd.addAgent(glm::value_ptr(feet), &params) : -1;
      if (slot < 0) {
        if (!impl.warnedCrowdFull)
          LOG_W("[Navigation] More than %d agents: the rest do not walk", kMaxAgents);
        impl.warnedCrowdFull = true;
      } else if (crowd.getAgent(slot)->state != DT_CROWDAGENT_STATE_WALKING) {
        crowd.removeAgent(slot); // not over walkable ground (yet): tried again next frame
      } else {
        record.slot = slot;
        record.map = &map;
        record.applied = settings;
        record.costs = settings.heedCosts && map.hasCosts();
        record.unsticking.way.clear();
        record.unsticking.passing = -1;
        ++placed;
        // It goes on at the body's speed. One whose nearest ground is more than kAgentTeleport away (it grew beside a
        // wall) is placed every frame until it gets there, and would only crawl if it began from rest each time.
        if (const CharacterController *character = components.tryGet<CharacterController>(entity))
          dtVset(crowd.getEditableAgent(slot)->vel, character->velocity.x, 0.0f, character->velocity.z);
        if (!impl.warnedSize && !Impl::fits(size, map.size())) {
          LOG_W(
              "[Navigation] An agent of radius %g and height %g is bigger than the map is made for (%g and %g): it may "
              "take ways it does not fit through; add its size to the `sizes` of nav.build",
              size.radius, size.height, map.settings.agentRadius, map.settings.agentHeight);
          impl.warnedSize = true;
        }
        if (record.active) {
          Map::Located goal;
          if (map.locate(record.target, kSnapDistance, false, goal))
            crowd.requestMoveTarget(slot, goal.ref, glm::value_ptr(goal.point));
        }
      }
    }
  }

  if (deltaTime > 0.0f) {
    float widest = 0.0f;
    for (const auto &[entity, record] : impl.agents)
      if (record.slot >= 0)
        widest = std::max(widest, record.map->crowd->getAgent(record.slot)->params.radius);
    for (const auto &[entity, record] : impl.agents)
      if (record.slot >= 0)
        seeAsFar(record.map->crowd->getEditableAgent(record.slot)->params, widest);
    impl.planByCosts();
    // Every map's are found before any crowd moves: what each sees of the others is of the same moment
    std::vector<std::vector<int>> passers;
    for (const std::unique_ptr<Map> &map : impl.maps)
      passers.push_back(impl.addPassers(*map));
    for (size_t i = 0; i < impl.maps.size(); ++i) {
      impl.maps[i]->crowd->update(deltaTime, nullptr);
      for (const int slot : passers[i])
        impl.maps[i]->crowd->removeAgent(slot);
    }
  }

  for (auto &[entity, record] : impl.agents) {
    if (record.slot < 0)
      continue;
    const NavAgent &settings = components.get<NavAgent>(entity);
    Transform &transform = components.get<Transform>(entity);
    CharacterController *character = components.tryGet<CharacterController>(entity);
    dtCrowd &crowd = *record.map->crowd;
    const dtCrowdAgent *agent = crowd.getAgent(record.slot);
    if (agent->state == DT_CROWDAGENT_STATE_OFFMESH) { // came to a link: the crowd has it no more until it is across
      Impl::enterLink(record, *agent, components);
      crowd.removeAgent(record.slot);
      record.slot = -1;
      continue;
    }
    record.velocity = glm::vec3(agent->vel[0], 0.0f, agent->vel[2]);

    if (record.active && deltaTime > 0.0f)
      unstick(entity, deltaTime);
    if (record.active && deltaTime > 0.0f && !record.onDetour()) {
      switch (agent->targetState) {
      case DT_CROWDAGENT_TARGET_FAILED:
        record.unreachable = true;
        record.active = false; // nowhere to go at all
        break;
      case DT_CROWDAGENT_TARGET_VALID:
        record.unreachable = record.unreachable || (agent->partial && !record.planning);
        if (horizontalDistance(toGlm(agent->npos), toGlm(agent->targetPos)) <= settings.stoppingDistance &&
            std::abs(agent->npos[1] - agent->targetPos[1]) <= kArrivalHeight) {
          record.active = false;
          crowd.resetMoveTarget(record.slot);
        }
        break;
      default:
        break; // the path is being made
      }
      if (!record.active)
        record.velocity = glm::vec3(0.0f);
    }
    record.state = record.unreachable                         ? AgentState::Unreachable
                   : record.active && record.unsticking.stuck ? AgentState::Stuck
                   : record.active                            ? AgentState::Moving
                   : record.hasTarget                         ? AgentState::Arrived
                                                              : AgentState::Idle;

    if (record.active) {
      if (character) {
        character->move = record.velocity;
        record.driving = true;
      } else {
        transform.position = toGlm(agent->npos); // the Transform is at the feet
      }
      faceAlong(settings, transform, record.velocity, deltaTime);
    } else if (character && record.driving) {
      character->move = glm::vec3(0.0f);
      record.driving = false;
    }
  }
  m_agentMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
}

bool NavigationSystem::moveAgent(Entity entity, const glm::vec3 &point) {
  Impl &impl = *m_impl;
  if (!m_built || !impl.components.has<NavAgent>(entity) || !impl.components.has<Transform>(entity))
    return false;
  const NavAgent &settings = impl.components.get<NavAgent>(entity);
  Map &map = impl.mapFor(NavigationAgentSize{settings.radius, settings.height});
  Map::Located goal;
  bool tooBig = false;
  if (!impl.findGoal(map, point, goal, tooBig))
    return false;
  Impl::AgentRecord &record = impl.agents[entity];
  // A chase asks again all the time: it goes on past what is in the way as long as that is still the way
  const glm::vec3 feet = impl.components.get<Transform>(entity).position -
                         characterAboveFeet(impl.components.tryGet<CharacterController>(entity),
                                            impl.components.get<Transform>(entity).scale);
  glm::vec3 before = record.target - feet, now = goal.point - feet;
  before.y = now.y = 0.0f;
  const float alike = record.onDetour() ? 0.0f : 0.5f; // the cosine between them: up to 60 degrees off
  if (!record.active || glm::dot(before, now) <= alike * glm::length(before) * glm::length(now))
    record.unsticking = {};
  record.hasTarget = true;
  record.active = true;
  record.unreachable = tooBig;
  record.wanted = point;
  record.target = goal.point;
  record.size = map.size();
  record.state = tooBig ? AgentState::Unreachable : record.unsticking.stuck ? AgentState::Stuck : AgentState::Moving;
  if (record.slot >= 0 && record.map == &map && !record.onDetour())
    map.crowd->requestMoveTarget(record.slot, goal.ref, glm::value_ptr(goal.point));
  return true;
}

void NavigationSystem::stopAgent(Entity entity) {
  Impl &impl = *m_impl;
  const auto it = impl.agents.find(entity);
  if (it == impl.agents.end())
    return;
  Impl::AgentRecord &record = it->second;
  if (record.slot >= 0) {
    record.map->crowd->resetMoveTarget(record.slot);
    dtCrowdAgent *agent = record.map->crowd->getEditableAgent(record.slot);
    dtVset(agent->vel, 0.0f, 0.0f, 0.0f); // it does not coast on
    dtVset(agent->dvel, 0.0f, 0.0f, 0.0f);
  }
  if (record.driving)
    if (CharacterController *character = impl.components.tryGet<CharacterController>(entity))
      character->move = glm::vec3(0.0f);
  record.driving = false;
  record.hasTarget = record.active = record.unreachable = false;
  record.velocity = glm::vec3(0.0f);
  record.state = AgentState::Idle;
  record.unsticking = {};
  if (record.crossing && !record.crossing->started)
    record.crossing.reset(); // (one off the ground lands first)
}

AgentState NavigationSystem::agentState(Entity entity) const {
  const auto it = m_impl->agents.find(entity);
  return it == m_impl->agents.end() ? AgentState::Idle : it->second.state;
}

glm::vec3 NavigationSystem::agentVelocity(Entity entity) const {
  const auto it = m_impl->agents.find(entity);
  return it == m_impl->agents.end() ? glm::vec3(0.0f) : it->second.velocity;
}

size_t NavigationSystem::agentCount() const {
  size_t count = 0;
  for (const auto &[entity, record] : m_impl->agents)
    count += record.slot >= 0 ? 1 : 0;
  return count;
}

void NavigationSystem::forEachAgent(const std::function<void(const AgentView &)> &visit) const {
  for (const auto &[entity, record] : m_impl->agents) {
    if (record.slot < 0)
      continue;
    const dtCrowdAgent *agent = record.map->crowd->getAgent(record.slot);
    AgentView view{entity, toGlm(agent->npos), record.target, record.velocity, record.state, record.hasTarget, {}};
    for (int i = 0; i < std::min(agent->ncorners, 3); ++i)
      view.corners.push_back(toGlm(&agent->cornerVerts[i * 3]));
    visit(view);
  }
}

void NavigationSystem::noteSight(const SightView &sight) {
  m_sights.erase(std::remove_if(m_sights.begin(), m_sights.end(),
                                [&](const auto &made) { return m_agentTime - made.second > kSightLifetime * 2.0f; }),
                 m_sights.end());
  for (auto &[view, time] : m_sights)
    if (view.entity == sight.entity) {
      view = sight;
      time = m_agentTime;
      return;
    }
  m_sights.emplace_back(sight, m_agentTime);
}

void NavigationSystem::forEachSight(const std::function<void(const SightView &)> &visit) const {
  for (const auto &[view, time] : m_sights)
    if (m_agentTime - time <= kSightLifetime)
      visit(view);
}
