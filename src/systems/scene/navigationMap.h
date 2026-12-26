#pragma once
// The map one size of agent walks (navigationMap.cpp), with its crowd. Only navigationSystem.cpp uses it: the public
// side is NavigationSystem, where what a map is and how it is made is told.

#include "components/navArea.h"
#include "components/navLink.h"
#include "components/terrain.h"
#include "foundation/ecs/componentManager.h"
#include "foundation/workerPool.h"
#include "systems/physics/physicsSystem.h"
#include "systems/scene/navigationSystem.h"

#include <DetourCommon.h>
#include <DetourCrowd.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>

#include <array>
#include <future>
#include <glm/glm.hpp>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

// The polygon reference of Detour holds the tile and the polygon in 22 bits: 2^11 tiles of up to 2^11 polygons each
constexpr int kMaxTiles = 2048;
// Every tile is made with a border as wide as the agent around it: a much wider one takes minutes
constexpr int kMaxRadiusVoxels = 256;
constexpr int kMaxAgents = 256;         // on all the maps together, so that a crowd has room for those of the others
constexpr unsigned short kFlagWalk = 1; // a polygon without it is left out of every query (a dropped island)
constexpr unsigned short kFlagLink = 2; // a NavLink, on top of kFlagWalk
// The crowd's filters: 0 for agents that use links and heed the ground's costs, plus these for those that do not
constexpr unsigned char kFilterNoLinks = 1, kFilterNoCosts = 2;

// The map for one size of agent, with the crowd that walks it
struct NavigationSystem::Map {
  PhysicsSystem &physics;
  ComponentManager &components;
  dtNavMesh *mesh = nullptr;
  dtNavMeshQuery *query = nullptr;
  dtQueryFilter filter;

  // What the settings and bounds make of the map, fixed at build()
  NavigationSettings settings;
  glm::vec3 origin{0.0f}; // the bounds' lowest corner
  glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
  float voxel = 0.2f, voxelHeight = 0.1f;
  float tileWorld = 12.8f;
  int tilesX = 0, tilesZ = 0;
  int walkableHeight = 0, walkableClimb = 0, walkableRadius = 0, borderSize = 0;
  bool warnedHeight = false;

  dtCrowd *crowd = nullptr;

  // The NavLinks as the tiles have them, in world space
  struct PlacedLink {
    glm::vec3 from, to;
    float radius;
    bool bidirectional;
    // The ends given to Detour: those, or the ground near them (see settleLinks)
    glm::vec3 mapFrom, mapTo;
  };
  using Links = std::unordered_map<Entity, PlacedLink>;
  Links links;
  // The long ones (their ends more than a tile apart), which Detour does not join by itself: its connection and the
  // ground at the far end, joined by joinLongLinks and to be parted before either's tile goes
  struct LongJoint {
    dtPolyRef connection, landing;
  };
  std::vector<LongJoint> longJoints;

  // The NavAreas and the terrains with a cost, as the tiles have them
  struct PlacedArea {
    glm::mat4 box{1.0f}; // from the cube of side 1 around the origin
    glm::vec3 low{0.0f}, high{0.0f};
    float cost = 1.0f, volume = 0.0f;
  };
  std::unordered_map<Entity, PlacedArea> areas;
  using LayerCosts = std::array<float, Terrain::kLayers>;
  std::unordered_map<Entity, LayerCosts> grounds;
  // The cost of each kind of ground, by the number its polygons have (dtPoly::getArea); 0 is plain ground. One more for
  // each cost there is, so that changing it is making the tiles again, as moving the box is
  std::vector<float> costs{1.0f};
  std::vector<std::pair<int, int>> pending; // tiles to make
  size_t makingCount = 0;                   // on the other thread now

  Map(PhysicsSystem &p, ComponentManager &c) : physics(p), components(c) {
    filter.setIncludeFlags(kFlagWalk);
    filter.setExcludeFlags(0);
  }
  ~Map() { release(); }
  Map(const Map &) = delete;
  Map &operator=(const Map &) = delete;

  NavigationAgentSize size() const { return {settings.agentRadius, settings.agentHeight}; }

  const dtNavMesh &view() const { return *mesh; } // the read-only side: its getTile is the public one

  // Drops the tiles being made: they are of a map, or of a level, that is going
  void dropMaking() {
    if (making.valid())
      making.wait();
    making = {};
  }

  void release() {
    dropMaking();
    // The crowd holds the mesh: it goes first
    dtFreeCrowd(crowd);
    crowd = nullptr;
    dtFreeNavMeshQuery(query);
    dtFreeNavMesh(mesh);
    query = nullptr;
    mesh = nullptr;
  }

  // The tiles' grid for the bounds and settings; false when it would hold too many tiles
  bool setup(const NavigationSettings &s, const glm::vec3 &min, const glm::vec3 &max);

  bool createMesh();

  enum class TileResult { Empty, Built, Failed };

  // What a tile is made from, taken on the main thread...
  struct TileInput {
    int tx = 0, tz = 0;
    glm::vec3 low{0.0f}, high{0.0f};
    std::vector<glm::vec3> vertices;
    std::vector<int> indices;
    int maxPolygons = 0;
    // The links whose near end is in the tile, as Detour takes them
    std::vector<float> linkEnds, linkRadii;
    std::vector<unsigned char> linkDirections;
    std::vector<unsigned int> linkEntities;
    // The boxes that touch it, the biggest first: from the world to the cube of side 1, and the kind of ground inside
    struct Area {
      glm::mat4 toBox;
      unsigned char kind;
    };
    std::vector<Area> areas;
    // What a terrain with costs has at each voxel column, by row (z), then x: its height and its kind. Empty without
    std::vector<std::pair<float, unsigned char>> ground;
  };
  // ...and what comes of it: Detour's data for the tile (null unless Built), freed here unless the mesh takes it
  struct TileData {
    struct Free {
      void operator()(unsigned char *bytes) const { dtFree(bytes); }
    };
    int tx = 0, tz = 0;
    TileResult result = TileResult::Empty;
    std::unique_ptr<unsigned char, Free> data;
    int size = 0;
    float tooTall = 0.0f;         // how tall, when that is why it failed
    bool tooManyPolygons = false; // the other reason worth telling
  };

  // The tiles being made on another thread; empty when none are
  std::future<std::vector<TileData>> making;

  // Makes these tiles from the triangles there are now, sharing them out among threads
  std::vector<TileData> makeTiles(const std::vector<std::pair<int, int>> &tiles, WorkerPool &workers) const;
  // And puts them in the mesh in place of those it has, in their order: the mesh is the same however they were shared
  // out. Returns how many have geometry.
  size_t buildTiles(const std::vector<std::pair<int, int>> &tiles, WorkerPool &workers);

  std::pair<int, int> tileOf(const glm::vec3 &point) const {
    const auto along = [this](float value, float start) {
      return static_cast<int>(glm::clamp(std::floor((value - start) / tileWorld), -1.0e6f, 1.0e6f));
    };
    return {along(point.x, origin.x), along(point.z, origin.z)};
  }

  TileInput collectTile(int tx, int tz) const;

  // Puts a tile in the mesh in place of the one that was there. Main thread, like everything that reads the mesh.
  TileResult installTile(TileData tile);

  // The numbers a tile is made with, copied for the thread that makes it
  struct TileSettings {
    NavigationSettings settings;
    glm::vec3 origin, boundsMin, boundsMax;
    float voxel, voxelHeight, tileWorld;
    int walkableHeight, walkableClimb, walkableRadius, borderSize;
    TileSettings(const Map &map)
        : settings(map.settings), origin(map.origin), boundsMin(map.boundsMin), boundsMax(map.boundsMax),
          voxel(map.voxel), voxelHeight(map.voxelHeight), tileWorld(map.tileWorld), walkableHeight(map.walkableHeight),
          walkableClimb(map.walkableClimb), walkableRadius(map.walkableRadius), borderSize(map.borderSize) {}
  };

  // The work itself (0.5 to 20 ms): touches nothing but its arguments, so any thread can do it
  static TileData makeTile(const TileSettings &with, TileInput input);

  static TileResult makeTile(const TileSettings &with, TileInput &input, TileData &out);

  int tileBitsOf() const;

  size_t polygonCount() const;

  // Whether an off-mesh connection has ground at both ends
  static bool joined(const dtMeshTile &tile, const dtPoly &link);

  // Takes the polygons of every island (polygons joined by their links, across tiles and over NavLinks too) of less
  // than `minRegionArea` square units out of the queries: the top of a tall box has no step up to it
  void markIslands();

  // Joins the long links that have their tiles; and parts those of a tile that is about to go
  void joinLongLinks();
  void partLongLinks(int tile);

  struct Located {
    dtPolyRef ref = 0;
    glm::vec3 point{0.0f};
    bool over = false; // the point is straight above or below the polygon, not beside it
  };

  // The walkable ground at `p`: a polygon surface from `stepHeight` above it down to `agentHeight` below, within
  // `snap` sideways. The one straight over or under the point wins (the nearest in height); with none, the nearest.
  bool locate(const glm::vec3 &p, float snap, bool mustBeOver, Located &result) const {
    return locate(p, snap, mustBeOver, settings.agentHeight, result);
  }
  bool locate(const glm::vec3 &p, float snap, bool mustBeOver, float below, Located &result) const;

  std::vector<std::pair<int, int>> tilesTouching(const glm::vec3 &min, const glm::vec3 &max) const;
  void queueTile(const std::pair<int, int> &tile);
  void queueTileAt(const glm::vec3 &point);
  void finishTiles(bool wait);
  void buildPending(WorkerPool &workers);
  bool isLinkConnected(Entity link) const;
  // Its ends are more than a tile apart: Detour does not join it
  bool isLong(const PlacedLink &link) const;
  void queueLink(const PlacedLink &link);
  // Takes the links there are now, and queues the tiles of those that changed
  void syncLinks();
  // The same with the areas and the terrains' costs
  void syncAreas();
  unsigned char kindOf(float cost) const;
  void addCost(float cost);
  void applyCosts();
  bool hasCosts() const { return costs.size() > 1; }
  // With the tiles in: Detour looks for the ground at a link's end only in the tile the end is in, so one beside a
  // tile's border may miss ground that is well within its radius. Such links get their ends moved onto it, and their
  // tiles are queued. True when any was.
  bool settleLinks();

  // ---- Past what the map does not know of (navigationDetour.cpp) ----
  struct Walker {
    Entity entity = -1;
    glm::vec3 feet{0.0f};
    float radius = 0.35f, height = 1.8f;
    uint32_t layers = 0; // that stop it
  };
  // The ground at `to`, if it can walk straight there: over the map, and with no body in the way
  std::optional<glm::vec3> clearTo(const Walker &walker, const glm::vec3 &from, const glm::vec3 &to) const;
  // How long the way over the map is; infinity when there is none
  float walkLength(const glm::vec3 &from, const glm::vec3 &to) const;
  // The points to go by to get past what is right before it, on its way to `next` and then `onward` (a point farther
  // on, or `next` again); none when there is no way that leaves it nearer
  std::vector<glm::vec3> wayAround(const Walker &walker, const glm::vec3 &forward, const glm::vec3 &next,
                                   const glm::vec3 &onward, bool leftFirst) const;
  // To a place, back the way it came, beside the way of somebody of that radius who comes toward it
  std::vector<glm::vec3> wayAside(const Walker &walker, const glm::vec3 &forward, float otherRadius) const;
};
