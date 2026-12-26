// The navigation mesh: tiles built by Recast from the physics world's triangles, queried with Detour.

#include "systems/scene/navigationSystem.h"
#include "systems/scene/navigationMotion.h"

#include "components/characterController.h"
#include "components/transform.h"
#include "foundation/logger.h"
#include "systems/physics/physicsSystem.h"
#include "systems/scene/transformSystem.h"

#include <DetourCommon.h>
#include <DetourCrowd.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace {
// A tile is this many voxels across (without its border): a build of a few milliseconds, and a tile's memory stays the
// same whatever the cell size is. A level of 580 x 580 units at the default cell size is 2000 tiles.
constexpr int kTileVoxels = 64;
// The polygon reference of Detour holds the tile and the polygon in 22 bits: 2^11 tiles of up to 2^11 polygons each
constexpr int kMaxTiles = 2048;
// Every tile is made with a border as wide as the agent around it: a much wider one takes minutes
constexpr int kMaxRadiusVoxels = 256;
constexpr int kMaxVoxelHeight = 8000; // a span's top is 13 bits in Recast
constexpr float kSnapDistance = 1.0f; // how far findPath moves an end point that is not on walkable ground
constexpr float kFarSnap = 10.0f;     // how far an agent looks for ground near a target it is too big to go to
constexpr float kSameSize = 0.001f;   // an agent this much bigger than a map's size still fits
constexpr int kMaxPathPolys = 4096;
constexpr int kMaxStraightPoints = 8192;
constexpr unsigned short kFlagWalk = 1;     // a polygon without it is left out of every query (a dropped island)
constexpr unsigned short kFlagLink = 2;     // a NavLink, on top of kFlagWalk
constexpr unsigned char kFilterNoLinks = 1; // the crowd's filter for agents that do not use them (0: those that do)
constexpr float kLinkMoved = 0.05f;         // a link moved less than this is where it was
constexpr float kLinkApproach = 1.0f;       // seconds an agent may take to get to the very end of a link it is beside
constexpr float kStraightTolerance = 0.06f; // points of a path within this of the line between their neighbors go
constexpr int kMaxAgents = 256;         // on all the maps together, so that a crowd has room for those of the others
constexpr float kMaxAgentRadius = 1.0f; // sizes the crowd's search grid: a bigger agent still works, a bit slower
constexpr float kArrivalHeight = 1.0f;  // how far above or below the target an agent may be and have arrived
constexpr float kSightLifetime = 0.5f;  // game seconds a sight check stays in the debug view

struct RecastDeleters {
  void operator()(rcHeightfield *p) const { rcFreeHeightField(p); }
  void operator()(rcCompactHeightfield *p) const { rcFreeCompactHeightfield(p); }
  void operator()(rcContourSet *p) const { rcFreeContourSet(p); }
  void operator()(rcPolyMesh *p) const { rcFreePolyMesh(p); }
  void operator()(rcPolyMeshDetail *p) const { rcFreePolyMeshDetail(p); }
};
template <typename T> using RecastPtr = std::unique_ptr<T, RecastDeleters>;

float distanceToSegment(const glm::vec3 &p, const glm::vec3 &a, const glm::vec3 &b) {
  const glm::vec3 ab = b - a;
  const float length2 = glm::dot(ab, ab);
  const float t = length2 > 0.0f ? glm::clamp(glm::dot(p - a, ab) / length2, 0.0f, 1.0f) : 0.0f;
  return glm::distance(p, a + ab * t);
}
} // namespace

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
  bool setup(const NavigationSettings &s, const glm::vec3 &min, const glm::vec3 &max) {
    settings = s;
    boundsMin = min;
    boundsMax = max;
    origin = min;
    voxel = s.cellSize;
    voxelHeight = voxel * 0.25f;
    tileWorld = voxel * static_cast<float>(kTileVoxels);
    // At most 65535: past what a tile can be tall (kMaxVoxelHeight), and Recast can still add to it
    const auto voxels = [](float length, float each, float least) {
      return static_cast<int>(std::min(std::max(least, std::ceil(length / each)), 65535.0f));
    };
    walkableHeight = voxels(s.agentHeight, voxelHeight, 3.0f);
    walkableClimb = voxels(s.stepHeight, voxelHeight, 0.0f);
    walkableRadius = voxels(s.agentRadius, voxel, 0.0f);
    borderSize = walkableRadius + 3;
    const glm::vec3 size = max - min;
    const double countX = std::ceil(static_cast<double>(size.x) / tileWorld);
    const double countZ = std::ceil(static_cast<double>(size.z) / tileWorld);
    if (countX * countZ > kMaxTiles)
      return false;
    tilesX = static_cast<int>(countX);
    tilesZ = static_cast<int>(countZ);
    return true;
  }

  bool createMesh() {
    release();
    const int count = tilesX * tilesZ;
    int tileBits = 0;
    while ((1 << tileBits) < count)
      ++tileBits;
    dtNavMeshParams params{};
    params.orig[0] = origin.x;
    params.orig[1] = origin.y;
    params.orig[2] = origin.z;
    params.tileWidth = tileWorld;
    params.tileHeight = tileWorld;
    params.maxTiles = 1 << tileBits;
    params.maxPolys = 1 << (22 - tileBits);
    mesh = dtAllocNavMesh();
    query = dtAllocNavMeshQuery();
    if (!mesh || !query || dtStatusFailed(mesh->init(&params)) || dtStatusFailed(query->init(mesh, 65535))) {
      release();
      return false;
    }
    crowd = dtAllocCrowd();
    if (!crowd || !crowd->init(kMaxAgents, std::max(kMaxAgentRadius, settings.agentRadius), mesh)) {
      release();
      return false;
    }
    // One set of avoidance settings for each AgentAvoidance (the number is the enum's value): the more samples, the
    // better it goes around others and the more it costs. Those are the ones of Recast's own demo.
    dtObstacleAvoidanceParams avoidance;
    std::memcpy(&avoidance, crowd->getObstacleAvoidanceParams(0), sizeof(avoidance));
    avoidance.velBias = 0.5f;
    avoidance.adaptiveDivs = 5;
    avoidance.adaptiveRings = 2;
    avoidance.adaptiveDepth = 1;
    crowd->setObstacleAvoidanceParams(static_cast<int>(AgentAvoidance::Low), &avoidance);
    avoidance.adaptiveDepth = 2;
    crowd->setObstacleAvoidanceParams(static_cast<int>(AgentAvoidance::Medium), &avoidance);
    avoidance.adaptiveDivs = 7;
    avoidance.adaptiveRings = 3;
    avoidance.adaptiveDepth = 3;
    crowd->setObstacleAvoidanceParams(static_cast<int>(AgentAvoidance::High), &avoidance);
    crowd->getEditableFilter(kFilterNoLinks)->setExcludeFlags(kFlagLink);
    return true;
  }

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

  // Makes the tile (tx, tz) from the triangles there are now and puts it in the mesh in place of the one it has
  TileResult buildTile(int tx, int tz) { return installTile(makeTile(*this, collectTile(tx, tz))); }

  std::pair<int, int> tileOf(const glm::vec3 &point) const {
    const auto along = [this](float value, float start) {
      return static_cast<int>(glm::clamp(std::floor((value - start) / tileWorld), -1.0e6f, 1.0e6f));
    };
    return {along(point.x, origin.x), along(point.z, origin.z)};
  }

  TileInput collectTile(int tx, int tz) const {
    TileInput input;
    input.tx = tx;
    input.tz = tz;
    input.maxPolygons = 1 << (22 - tileBitsOf());
    const float border = static_cast<float>(borderSize) * voxel;
    glm::vec3 low(origin.x + static_cast<float>(tx) * tileWorld, boundsMin.y,
                  origin.z + static_cast<float>(tz) * tileWorld);
    glm::vec3 high(low.x + tileWorld, boundsMax.y, low.z + tileWorld);
    low.x -= border;
    low.z -= border;
    high.x += border;
    high.z += border;
    physics.collectTriangles(low, high, input.vertices, input.indices);
    input.low = low;
    input.high = high;
    for (const auto &[entity, link] : links) {
      if (tileOf(link.mapFrom) != std::make_pair(tx, tz))
        continue;
      input.linkEnds.insert(input.linkEnds.end(),
                            {link.mapFrom.x, link.mapFrom.y, link.mapFrom.z, link.mapTo.x, link.mapTo.y, link.mapTo.z});
      input.linkRadii.push_back(link.radius);
      input.linkDirections.push_back(link.bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
      input.linkEntities.push_back(static_cast<unsigned int>(entity));
    }
    return input;
  }

  // Puts a tile in the mesh in place of the one that was there. Main thread, like everything that reads the mesh.
  TileResult installTile(TileData tile) {
    if (const dtTileRef old = mesh->getTileRefAt(tile.tx, tile.tz, 0))
      mesh->removeTile(old, nullptr, nullptr);
    if (tile.tooTall > 0.0f && !warnedHeight) {
      LOG_W("[Navigation] A tile is %.0f units tall, more than %d voxels: leaving it out; use a lower top or a bigger "
            "cell size",
            tile.tooTall, kMaxVoxelHeight);
      warnedHeight = true;
    }
    if (tile.tooManyPolygons)
      LOG_W("[Navigation] Tile (%d, %d) holds too many polygons: leaving it out; use a bigger cell size", tile.tx,
            tile.tz);
    if (tile.result != TileResult::Built)
      return tile.result;
    if (dtStatusFailed(mesh->addTile(tile.data.get(), tile.size, DT_TILE_FREE_DATA, 0, nullptr)))
      return TileResult::Failed;
    tile.data.release(); // the mesh's now
    return TileResult::Built;
  }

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
  static TileData makeTile(const TileSettings &with, TileInput input) {
    TileData tile;
    tile.tx = input.tx;
    tile.tz = input.tz;
    tile.result = makeTile(with, input, tile);
    return tile;
  }

  static TileResult makeTile(const TileSettings &with, TileInput &input, TileData &out) {
    const int tx = input.tx, tz = input.tz;
    glm::vec3 low = input.low, high = input.high;
    std::vector<glm::vec3> &vertices = input.vertices;
    const std::vector<int> &indices = input.indices;
    const auto &[settings, origin, boundsMin, boundsMax, voxel, voxelHeight, tileWorld, walkableHeight, walkableClimb,
                 walkableRadius, borderSize] = with;
    const float border = static_cast<float>(borderSize) * voxel;
    if (indices.empty())
      return TileResult::Empty;

    // The tile reaches from the lowest to the highest triangle (inside the bounds), not the whole bounds
    float lowY = std::numeric_limits<float>::max(), highY = std::numeric_limits<float>::lowest();
    for (const glm::vec3 &v : vertices) {
      lowY = std::min(lowY, v.y);
      highY = std::max(highY, v.y);
    }
    low.y = std::max(lowY, boundsMin.y);
    high.y = std::min(highY, boundsMax.y);
    if (high.y < low.y)
      return TileResult::Empty;
    if ((high.y - low.y) / voxelHeight > static_cast<float>(kMaxVoxelHeight)) {
      out.tooTall = high.y - low.y;
      return TileResult::Failed;
    }

    rcContext context(false);
    rcConfig config{};
    config.cs = voxel;
    config.ch = voxelHeight;
    config.walkableSlopeAngle = settings.maxSlope;
    config.walkableHeight = walkableHeight;
    config.walkableClimb = walkableClimb;
    config.walkableRadius = walkableRadius;
    config.maxEdgeLen = static_cast<int>(12.0f / voxel);
    config.maxSimplificationError = 1.3f;
    // Islands are judged by area over the whole map afterwards (markIslands): here only specks of a few voxels go
    config.minRegionArea = 9;
    config.mergeRegionArea = 400;
    config.maxVertsPerPoly = 6;
    config.tileSize = kTileVoxels;
    config.borderSize = borderSize;
    config.width = kTileVoxels + borderSize * 2;
    config.height = kTileVoxels + borderSize * 2;
    config.detailSampleDist = voxel * 1.5f;
    config.detailSampleMaxError = voxel * 0.25f;
    rcVcopy(config.bmin, glm::value_ptr(low));
    rcVcopy(config.bmax, glm::value_ptr(high));
    config.bmin[0] = origin.x + static_cast<float>(tx) * tileWorld - border;
    config.bmin[2] = origin.z + static_cast<float>(tz) * tileWorld - border;
    config.bmax[0] = config.bmin[0] + static_cast<float>(config.width) * voxel;
    config.bmax[2] = config.bmin[2] + static_cast<float>(config.height) * voxel;

    const int triangleCount = static_cast<int>(indices.size() / 3);
    RecastPtr<rcHeightfield> heightfield(rcAllocHeightfield());
    if (!heightfield || !rcCreateHeightfield(&context, *heightfield, config.width, config.height, config.bmin,
                                             config.bmax, config.cs, config.ch))
      return TileResult::Failed;
    std::vector<unsigned char> areas(static_cast<size_t>(triangleCount), 0);
    rcMarkWalkableTriangles(&context, config.walkableSlopeAngle, glm::value_ptr(vertices[0]),
                            static_cast<int>(vertices.size()), indices.data(), triangleCount, areas.data());
    if (!rcRasterizeTriangles(&context, glm::value_ptr(vertices[0]), static_cast<int>(vertices.size()), indices.data(),
                              areas.data(), triangleCount, *heightfield, config.walkableClimb))
      return TileResult::Failed;
    vertices.clear();
    vertices.shrink_to_fit();

    rcFilterLowHangingWalkableObstacles(&context, config.walkableClimb, *heightfield);
    rcFilterLedgeSpans(&context, config.walkableHeight, config.walkableClimb, *heightfield);
    rcFilterWalkableLowHeightSpans(&context, config.walkableHeight, *heightfield);

    RecastPtr<rcCompactHeightfield> compact(rcAllocCompactHeightfield());
    if (!compact ||
        !rcBuildCompactHeightfield(&context, config.walkableHeight, config.walkableClimb, *heightfield, *compact))
      return TileResult::Failed;
    heightfield.reset();
    if (!rcErodeWalkableArea(&context, config.walkableRadius, *compact) || !rcBuildDistanceField(&context, *compact) ||
        !rcBuildRegions(&context, *compact, config.borderSize, config.minRegionArea, config.mergeRegionArea))
      return TileResult::Failed;

    RecastPtr<rcContourSet> contours(rcAllocContourSet());
    if (!contours || !rcBuildContours(&context, *compact, config.maxSimplificationError, config.maxEdgeLen, *contours))
      return TileResult::Failed;
    if (contours->nconts == 0)
      return TileResult::Empty;
    RecastPtr<rcPolyMesh> polyMesh(rcAllocPolyMesh());
    if (!polyMesh || !rcBuildPolyMesh(&context, *contours, config.maxVertsPerPoly, *polyMesh))
      return TileResult::Failed;
    RecastPtr<rcPolyMeshDetail> detail(rcAllocPolyMeshDetail());
    if (!detail || !rcBuildPolyMeshDetail(&context, *polyMesh, *compact, config.detailSampleDist,
                                          config.detailSampleMaxError, *detail))
      return TileResult::Failed;
    if (polyMesh->npolys == 0)
      return TileResult::Empty;
    if (polyMesh->nverts >= 0xffff ||
        polyMesh->npolys + static_cast<int>(input.linkEntities.size()) > input.maxPolygons) {
      out.tooManyPolygons = true;
      return TileResult::Failed;
    }
    for (int i = 0; i < polyMesh->npolys; ++i) {
      polyMesh->areas[i] = 0;
      polyMesh->flags[i] = kFlagWalk;
    }
    // A voxel column's top is its surface rounded up to the next voxel, so every height is too high by half a voxel
    // on average: the whole tile moves down by that
    const float lower = voxelHeight * 0.5f;
    polyMesh->bmin[1] -= lower;
    polyMesh->bmax[1] -= lower;
    for (int i = 0; i < detail->nverts; ++i)
      detail->verts[i * 3 + 1] -= lower;

    dtNavMeshCreateParams params{};
    params.verts = polyMesh->verts;
    params.vertCount = polyMesh->nverts;
    params.polys = polyMesh->polys;
    params.polyAreas = polyMesh->areas;
    params.polyFlags = polyMesh->flags;
    params.polyCount = polyMesh->npolys;
    params.nvp = polyMesh->nvp;
    params.detailMeshes = detail->meshes;
    params.detailVerts = detail->verts;
    params.detailVertsCount = detail->nverts;
    params.detailTris = detail->tris;
    params.detailTriCount = detail->ntris;
    params.walkableHeight = settings.agentHeight;
    params.walkableRadius = settings.agentRadius;
    params.walkableClimb = static_cast<float>(walkableClimb) * voxelHeight;
    params.tileX = tx;
    params.tileY = tz;
    params.tileLayer = 0;
    rcVcopy(params.bmin, polyMesh->bmin);
    rcVcopy(params.bmax, polyMesh->bmax);
    params.cs = config.cs;
    params.ch = config.ch;
    params.buildBvTree = true;
    const std::vector<unsigned short> linkFlags(input.linkEntities.size(), kFlagWalk | kFlagLink);
    const std::vector<unsigned char> linkAreas(input.linkEntities.size(), 0);
    params.offMeshConCount = static_cast<int>(input.linkEntities.size());
    params.offMeshConVerts = input.linkEnds.data();
    params.offMeshConRad = input.linkRadii.data();
    params.offMeshConDir = input.linkDirections.data();
    params.offMeshConFlags = linkFlags.data();
    params.offMeshConAreas = linkAreas.data();
    params.offMeshConUserID = input.linkEntities.data();

    unsigned char *data = nullptr;
    int dataSize = 0;
    if (!dtCreateNavMeshData(&params, &data, &dataSize))
      return TileResult::Failed;
    out.data.reset(data);
    out.size = dataSize;
    return TileResult::Built;
  }

  int tileBitsOf() const {
    int bits = 0;
    while ((1 << bits) < mesh->getMaxTiles())
      ++bits;
    return bits;
  }

  size_t polygonCount() const {
    size_t count = 0;
    for (int i = 0; i < mesh->getMaxTiles(); ++i)
      if (const dtMeshTile *tile = view().getTile(i); tile && tile->header)
        count += static_cast<size_t>(tile->header->polyCount);
    return count;
  }

  // Whether an off-mesh connection has ground at both ends
  static bool joined(const dtMeshTile &tile, const dtPoly &link) {
    bool ends[2] = {false, false};
    for (unsigned int at = link.firstLink; at != DT_NULL_LINK; at = tile.links[at].next)
      if (tile.links[at].edge < 2)
        ends[tile.links[at].edge] = true;
    return ends[0] && ends[1];
  }

  // Takes the polygons of every island (polygons joined by their links, across tiles and over NavLinks too) of less
  // than `minRegionArea` square units out of the queries: the top of a tall box has no step up to it
  void markIslands() {
    const int maxTiles = mesh->getMaxTiles();
    std::vector<size_t> offset(static_cast<size_t>(maxTiles) + 1, 0);
    for (int i = 0; i < maxTiles; ++i) {
      const dtMeshTile *tile = view().getTile(i);
      offset[static_cast<size_t>(i) + 1] =
          offset[static_cast<size_t>(i)] + (tile && tile->header ? static_cast<size_t>(tile->header->polyCount) : 0);
    }
    std::vector<size_t> parent(offset.back());
    std::iota(parent.begin(), parent.end(), size_t(0));
    const auto find = [&parent](size_t x) {
      while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
      }
      return x;
    };
    std::vector<double> area(offset.back(), 0.0);
    for (int i = 0; i < maxTiles; ++i) {
      const dtMeshTile *tile = view().getTile(i);
      if (!tile || !tile->header)
        continue;
      for (int p = 0; p < tile->header->polyCount; ++p) {
        const dtPoly &poly = tile->polys[p];
        const size_t id = offset[static_cast<size_t>(i)] + static_cast<size_t>(p);
        double twice = 0.0;
        for (int v = 0; v < poly.vertCount; ++v) {
          const float *a = &tile->verts[poly.verts[v] * 3];
          const float *b = &tile->verts[poly.verts[(v + 1) % poly.vertCount] * 3];
          twice += static_cast<double>(a[0]) * b[2] - static_cast<double>(b[0]) * a[2];
        }
        area[id] = std::abs(twice) * 0.5;
        for (unsigned int link = poly.firstLink; link != DT_NULL_LINK; link = tile->links[link].next) {
          unsigned int salt, otherTile, otherPoly;
          mesh->decodePolyId(tile->links[link].ref, salt, otherTile, otherPoly);
          const size_t other = offset[otherTile] + otherPoly;
          const size_t a = find(id), b = find(other);
          if (a != b)
            parent[std::max(a, b)] = std::min(a, b); // the lowest index is the root: the same on every run
        }
      }
    }
    std::vector<double> total(offset.back(), 0.0);
    for (size_t id = 0; id < area.size(); ++id)
      total[find(id)] += area[id];
    for (int i = 0; i < maxTiles; ++i) {
      const dtMeshTile *tile = view().getTile(i);
      if (!tile || !tile->header)
        continue;
      const dtPolyRef base = mesh->getPolyRefBase(tile);
      for (int p = 0; p < tile->header->polyCount; ++p) {
        const size_t id = offset[static_cast<size_t>(i)] + static_cast<size_t>(p);
        const bool keep = total[find(id)] >= static_cast<double>(settings.minRegionArea);
        const bool link = tile->polys[p].getType() == DT_POLYTYPE_OFFMESH_CONNECTION;
        const bool leads = !link || joined(*tile, tile->polys[p]); // else agents would go and wait at its end
        mesh->setPolyFlags(base | static_cast<dtPolyRef>(p), static_cast<unsigned short>(!keep || !leads ? 0
                                                                                         : link ? kFlagWalk | kFlagLink
                                                                                                : kFlagWalk));
      }
    }
  }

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
  bool locate(const glm::vec3 &p, float snap, bool mustBeOver, float below, Located &result) const {
    const float climb = static_cast<float>(walkableClimb) * voxelHeight;
    const float above = climb;
    const float tolerance = voxelHeight * 0.5f;
    // (its square: Detour compares squared distances, and with only infinite ones it finds no edge and reads a null)
    if (!std::isfinite(glm::dot(p, p)) || std::isnan(snap))
      return false;
    // The search box, cut to the tiles' grid: Detour walks every tile cell the box covers, built or not, so a huge
    // `snap` (nav.nearest(p, 1e9)) would loop for minutes over empty cells
    const float gridHighX = origin.x + static_cast<float>(tilesX) * tileWorld;
    const float gridHighZ = origin.z + static_cast<float>(tilesZ) * tileWorld;
    const float lowX = std::max(p.x - snap, origin.x), highX = std::min(p.x + snap, gridHighX);
    const float lowZ = std::max(p.z - snap, origin.z), highZ = std::min(p.z + snap, gridHighZ);
    if (lowX > highX || lowZ > highZ)
      return false;
    const float center[3] = {(lowX + highX) * 0.5f, p.y - (below - above) * 0.5f, (lowZ + highZ) * 0.5f};
    const float half[3] = {(highX - lowX) * 0.5f, (below + above) * 0.5f + tolerance, (highZ - lowZ) * 0.5f};
    // Every polygon in the box, however many: a wide search (nav.nearest far away) over a fine mesh finds hundreds, and
    // a fixed-size list would keep the first ones, not the nearest
    class Collector final : public dtPolyQuery {
    public:
      std::vector<dtPolyRef> refs;
      void process(const dtMeshTile *, dtPoly **, dtPolyRef *found, int foundCount) override {
        refs.insert(refs.end(), found, found + foundCount);
      }
    } collector;
    if (dtStatusFailed(query->queryPolygons(center, half, &filter, &collector)))
      return false;
    float best = std::numeric_limits<float>::max();
    bool found = false;
    for (const dtPolyRef ref : collector.refs) {
      float closest[3];
      bool over = false;
      if (dtStatusFailed(query->closestPointOnPoly(ref, glm::value_ptr(p), closest, &over)))
        continue;
      if (mustBeOver && !over)
        continue;
      const float dx = closest[0] - p.x, dz = closest[2] - p.z, dy = closest[1] - p.y;
      if (dx * dx + dz * dz > snap * snap + 1e-6f || dy < -below - tolerance || dy > above + tolerance)
        continue;
      const float cost = over ? std::abs(dy) : 1000.0f + dx * dx + dz * dz + dy * dy;
      if (cost < best) {
        best = cost;
        found = true;
        result.ref = ref;
        result.point = glm::vec3(closest[0], closest[1], closest[2]);
        result.over = over;
      }
    }
    return found;
  }

  std::vector<std::pair<int, int>> tilesTouching(const glm::vec3 &min, const glm::vec3 &max) const;
  void queueTile(const std::pair<int, int> &tile);
  void queueTileAt(const glm::vec3 &point);
  void finishTiles(bool wait);
  void buildPending();
  bool isLinkConnected(Entity link) const;
  // Takes the links there are now, and queues the tiles of those that changed
  void syncLinks(bool warns);
  // With the tiles in: Detour looks for the ground at a link's end only in the tile the end is in, so one beside a
  // tile's border may miss ground that is well within its radius. Such links get their ends moved onto it, and their
  // tiles are queued. True when any was.
  bool settleLinks();
};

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
  };

  std::unordered_map<Entity, AgentRecord> agents;
  bool warnedCrowdFull = false, warnedSize = false;

  Impl(PhysicsSystem &p, ComponentManager &c) : physics(p), components(c) {}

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
    map.syncLinks(first);
    map.pending.clear(); // all of them are made now
    size_t withGeometry = 0;
    for (int tz = 0; tz < map.tilesZ; ++tz)
      for (int tx = 0; tx < map.tilesX; ++tx)
        if (map.buildTile(tx, tz) != Map::TileResult::Empty)
          ++withGeometry;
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
      map.buildPending();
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

// The tiles a box touches, as (x, z) pairs; a tile's border sees what stands beside it, so a change near an edge is
// the neighbor's too
std::vector<std::pair<int, int>> NavigationSystem::Map::tilesTouching(const glm::vec3 &min,
                                                                      const glm::vec3 &max) const {
  std::vector<std::pair<int, int>> tiles;
  if (!std::isfinite(min.x + min.y + min.z + max.x + max.y + max.z))
    return tiles;
  const float reach = static_cast<float>(borderSize) * voxel;
  const glm::vec3 low = glm::min(min, max) - glm::vec3(reach, 0.0f, reach);
  const glm::vec3 high = glm::max(min, max) + glm::vec3(reach, 0.0f, reach);
  const auto tileRange = [&](float lowValue, float highValue, float originValue, int count, int &first, int &last) {
    const double a = std::floor(static_cast<double>(lowValue - originValue) / tileWorld);
    const double b = std::floor(static_cast<double>(highValue - originValue) / tileWorld);
    first = static_cast<int>(std::max(a, 0.0));
    last = static_cast<int>(std::min(b, static_cast<double>(count - 1)));
    return a <= count - 1 && b >= 0 && first <= last;
  };
  int firstX, lastX, firstZ, lastZ;
  if (!tileRange(low.x, high.x, origin.x, tilesX, firstX, lastX) ||
      !tileRange(low.z, high.z, origin.z, tilesZ, firstZ, lastZ))
    return tiles;
  for (int tz = firstZ; tz <= lastZ; ++tz)
    for (int tx = firstX; tx <= lastX; ++tx)
      tiles.emplace_back(tx, tz);
  return tiles;
}

void NavigationSystem::Map::queueTile(const std::pair<int, int> &tile) {
  if (std::find(pending.begin(), pending.end(), tile) == pending.end())
    pending.push_back(tile);
}

// Makes the tiles that wait, now
void NavigationSystem::Map::buildPending() {
  for (const auto &[tx, tz] : pending)
    buildTile(tx, tz);
  pending.clear();
  markIslands();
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
    map->syncLinks(map == m_impl->maps.front());
    map->finishTiles(true); // they are of before the change: in first, so the ones made now stay
    for (const auto &[tx, tz] : tiles)
      map->buildTile(tx, tz);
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

// Puts the tiles made on the other thread in the map, waiting for them or only if they are done
void NavigationSystem::Map::finishTiles(bool wait) {
  if (!making.valid() || (!wait && making.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
    return;
  for (TileData &tile : making.get())
    installTile(std::move(tile));
  makingCount = 0;
}

void NavigationSystem::update(bool inBackground) {
  if (m_dirty && m_built) {
    build(m_min, m_max, m_settings); // all of it: the tiles waiting are made by this
    return;
  }
  if (!m_built)
    return;
  syncLinks();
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
  map.buildPending();
  if (map.settleLinks() && !inBackground) // in the background they are the next frames' work
    map.buildPending();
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
                                      const std::function<void(const glm::vec3 *corners, int count)> &visit,
                                      const std::optional<NavigationAgentSize> &size) const {
  if (!m_built)
    return;
  const dtNavMesh &mesh = *m_impl->mapFor(size).mesh;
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
        visit(corners, poly.vertCount);
    }
  }
}

// ---- Agents ----

namespace {
dtCrowdAgentParams crowdParams(const NavAgent &agent) {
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
  params.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
  if (agent.avoidance != AgentAvoidance::Off)
    params.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE;
  if (agent.separation > 0.0f)
    params.updateFlags |= DT_CROWD_SEPARATION;
  params.obstacleAvoidanceType = static_cast<unsigned char>(agent.avoidance);
  params.queryFilterType = agent.useLinks ? 0 : kFilterNoLinks;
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

void NavigationSystem::Map::queueTileAt(const glm::vec3 &point) {
  const std::pair<int, int> tile = tileOf(point);
  if (tile.first >= 0 && tile.second >= 0 && tile.first < tilesX && tile.second < tilesZ)
    queueTile(tile);
}

void NavigationSystem::syncLinks() {
  for (const std::unique_ptr<Map> &map : m_impl->maps)
    map->syncLinks(map == m_impl->maps.front());
}

bool NavigationSystem::Map::settleLinks() {
  bool moved = false;
  for (auto &[entity, link] : links) {
    if (isLinkConnected(entity))
      continue;
    const auto groundAt = [&, reach = link.radius](const glm::vec3 &end) -> std::optional<glm::vec3> {
      Located ground;
      if (!locate(end, reach, false, ground))
        return std::nullopt;
      // A little into it: right on the border, the point would be in either tile
      const glm::vec3 way(ground.point.x - end.x, 0.0f, ground.point.z - end.z);
      return glm::length(way) > 1e-4f ? ground.point + glm::normalize(way) * 0.02f : ground.point;
    };
    const std::optional<glm::vec3> from = groundAt(link.from), to = groundAt(link.to);
    if (!from || !to || (glm::distance(*from, link.mapFrom) < 0.005f && glm::distance(*to, link.mapTo) < 0.005f))
      continue; // no ground, or it did not help
    queueTileAt(link.mapFrom);
    link.mapFrom = *from;
    link.mapTo = *to;
    queueTileAt(link.mapFrom);
    moved = true;
  }
  return moved;
}

void NavigationSystem::Map::syncLinks(bool warns) {
  for (auto it = links.begin(); it != links.end();) {
    const NavLink *link = components.tryGet<NavLink>(it->first);
    if (link && link->enabled && components.has<Transform>(it->first)) {
      ++it;
      continue;
    }
    queueTileAt(it->second.mapFrom);
    it = links.erase(it);
  }
  components.forEachComponent<NavLink>([&](Entity entity, NavLink &link) {
    const Transform *transform = components.tryGet<Transform>(entity);
    if (!link.enabled || !transform)
      return;
    const glm::vec3 to(TransformSystem::calculateModelMatrix(*transform) * glm::vec4(link.to, 1.0f));
    const PlacedLink placed{transform->position, to, std::max(link.radius, 0.05f), link.bidirectional,
                            transform->position, to};
    if (!std::isfinite(glm::dot(placed.from, placed.from) + glm::dot(to, to) + placed.radius))
      return;
    const auto had = links.find(entity);
    if (had != links.end()) {
      const PlacedLink &old = had->second;
      if (glm::distance(old.from, placed.from) <= kLinkMoved && glm::distance(old.to, to) <= kLinkMoved &&
          old.radius == placed.radius && old.bidirectional == placed.bidirectional)
        return;
      queueTileAt(old.mapFrom);
    }
    links[entity] = placed;
    queueTileAt(placed.from);
    const auto nearTile = tileOf(placed.from), farTile = tileOf(to);
    if (warns && (std::abs(nearTile.first - farTile.first) > 1 || std::abs(nearTile.second - farTile.second) > 1))
      LOG_W(
          "[Navigation] The NavLink of entity %d is too long (%.1f units): its ends must be in the same tile of the map "
          "or in two side by side (tiles are %.1f units)",
          entity, glm::distance(placed.from, to), tileWorld);
  });
}

bool NavigationSystem::isLinkConnected(Entity link) const {
  return m_built && m_impl->maps.front()->isLinkConnected(link);
}

bool NavigationSystem::Map::isLinkConnected(Entity link) const {
  const auto placed = links.find(link);
  if (placed == links.end())
    return false;
  const auto [tx, tz] = tileOf(placed->second.mapFrom);
  const dtMeshTile *tile = view().getTileAt(tx, tz, 0);
  if (!tile || !tile->header)
    return false;
  for (int i = 0; i < tile->header->offMeshConCount; ++i) {
    const dtOffMeshConnection &connection = tile->offMeshCons[i];
    if (connection.userId != static_cast<unsigned int>(link))
      continue;
    return joined(*tile, tile->polys[connection.poly]);
  }
  return false;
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

void NavigationSystem::updateAgents(float deltaTime) {
  Impl &impl = *m_impl;
  ComponentManager &components = impl.components;
  const auto started = std::chrono::steady_clock::now();
  m_agentTime += std::max(deltaTime, 0.0f);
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
        if (!(record.applied == settings)) {
          const dtCrowdAgentParams params = crowdParams(settings);
          crowd.updateAgentParameters(record.slot, &params);
          record.applied = settings;
        }
        agent->corridor.movePosition(glm::value_ptr(feet), map.query, crowd.getFilter(agent->params.queryFilterType));
        dtVcopy(agent->npos, agent->corridor.getPos());
        // What the body really did (a wall stops it) is the velocity the crowd goes on from
        if (const CharacterController *character = components.tryGet<CharacterController>(entity))
          dtVset(agent->vel, character->velocity.x, 0.0f, character->velocity.z);
      }
    }
    if (record.slot < 0) {
      const dtCrowdAgentParams params = crowdParams(settings);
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

    if (record.active && deltaTime > 0.0f) {
      switch (agent->targetState) {
      case DT_CROWDAGENT_TARGET_FAILED:
        record.unreachable = true;
        record.active = false; // nowhere to go at all
        break;
      case DT_CROWDAGENT_TARGET_VALID:
        record.unreachable = record.unreachable || agent->partial;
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
    record.state = record.unreachable ? AgentState::Unreachable
                   : record.active    ? AgentState::Moving
                   : record.hasTarget ? AgentState::Arrived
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
  record.hasTarget = true;
  record.active = true;
  record.unreachable = tooBig;
  record.wanted = point;
  record.target = goal.point;
  record.size = map.size();
  record.state = tooBig ? AgentState::Unreachable : AgentState::Moving;
  if (record.slot >= 0 && record.map == &map)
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
