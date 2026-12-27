// The map of one size of agent: tiles built by Recast from the physics world's triangles, the ground under a point, and
// the NavLinks between two places of it.

#include "systems/scene/navigationMap.h"

#include "components/transform.h"
#include "foundation/logger.h"
#include "systems/scene/transformSystem.h"

#include <DetourNavMeshBuilder.h>
#include <Recast.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <numeric>
#include <optional>

namespace {
// A tile is this many voxels across (without its border): a build of a few milliseconds, and a tile's memory stays the
// same whatever the cell size is. A level of 580 x 580 units at the default cell size is 2000 tiles.
constexpr int kTileVoxels = 64;
constexpr int kMaxVoxelHeight = 8000;   // a span's top is 13 bits in Recast
constexpr float kLinkMoved = 0.05f;     // a link moved less than this is where it was
constexpr float kMaxAgentRadius = 1.0f; // sizes the crowd's search grid: a bigger agent still works, a bit slower

struct RecastDeleters {
  void operator()(rcHeightfield *p) const { rcFreeHeightField(p); }
  void operator()(rcCompactHeightfield *p) const { rcFreeCompactHeightfield(p); }
  void operator()(rcContourSet *p) const { rcFreeContourSet(p); }
  void operator()(rcPolyMesh *p) const { rcFreePolyMesh(p); }
  void operator()(rcPolyMeshDetail *p) const { rcFreePolyMeshDetail(p); }
};
template <typename T> using RecastPtr = std::unique_ptr<T, RecastDeleters>;

constexpr size_t kMaxKinds = 62; // of ground: Recast has 6 bits for them, and keeps 0 and 63
constexpr float kLeastCost = 0.05f, kMostCost = 1000.0f;
float usableCost(float cost) { return std::isfinite(cost) ? std::clamp(cost, kLeastCost, kMostCost) : 1.0f; }

// Gives the ground that can be walked on its kind: the terrain's paint, and the boxes over it
template <typename Input> void markKinds(rcCompactHeightfield &field, const Input &input) {
  const auto recastKind = [](unsigned char kind) { return kind == 0 ? RC_WALKABLE_AREA : kind; };
  const float above = field.ch * 2.0f; // a surface is up to a voxel off, and a box may end right on the ground
  for (int z = 0; z < field.height; ++z)
    for (int x = 0; x < field.width; ++x) {
      const rcCompactCell &cell = field.cells[x + z * field.width];
      const unsigned first = cell.index, count = cell.count;
      for (unsigned i = first; i < first + count; ++i) {
        if (field.areas[i] == RC_NULL_AREA)
          continue;
        const glm::vec3 at(field.bmin[0] + (static_cast<float>(x) + 0.5f) * field.cs,
                           field.bmin[1] + static_cast<float>(field.spans[i].y) * field.ch,
                           field.bmin[2] + (static_cast<float>(z) + 0.5f) * field.cs);
        if (!input.ground.empty()) {
          const auto &[height, kind] = input.ground[static_cast<size_t>(x + z * field.width)];
          if (std::abs(height - at.y) <= above + field.cs) // (its own ground, not a bridge over it)
            field.areas[i] = recastKind(kind);
        }
        for (const auto &area : input.areas) {
          const auto inside = [&](float lift) {
            const glm::vec3 p(area.toBox * glm::vec4(at.x, at.y + lift, at.z, 1.0f));
            return std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 0.5f;
          };
          if (inside(0.0f) || inside(above) || inside(-above))
            field.areas[i] = recastKind(area.kind);
        }
      }
    }
}
} // namespace

bool NavigationSystem::Map::setup(const NavigationSettings &s, const glm::vec3 &min, const glm::vec3 &max) {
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

bool NavigationSystem::Map::createMesh() {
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
  for (const unsigned char without : {kFilterNoLinks, static_cast<unsigned char>(kFilterNoLinks | kFilterNoCosts)})
    crowd->getEditableFilter(without)->setExcludeFlags(kFlagLink);
  return true;
}

std::vector<NavigationSystem::Map::TileData>
NavigationSystem::Map::makeTiles(const std::vector<std::pair<int, int>> &tiles, WorkerPool &workers) const {
  std::vector<TileData> made(tiles.size());
  const TileSettings with(*this);
  workers.run(tiles.size(), 1, [&](size_t i, size_t) {
    made[i] = makeTile(with, collectTile(tiles[i].first, tiles[i].second)); // (only reads the level, which waits)
  });
  return made;
}

size_t NavigationSystem::Map::buildTiles(const std::vector<std::pair<int, int>> &tiles, WorkerPool &workers) {
  size_t withGeometry = 0;
  for (TileData &tile : makeTiles(tiles, workers))
    if (installTile(std::move(tile)) != TileResult::Empty)
      ++withGeometry;
  joinLongLinks();
  return withGeometry;
}

NavigationSystem::Map::TileInput NavigationSystem::Map::collectTile(int tx, int tz) const {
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
    const auto add = [&input, &placed = link, id = static_cast<unsigned int>(entity)](const glm::vec3 &from,
                                                                                      const glm::vec3 &to) {
      input.linkEnds.insert(input.linkEnds.end(), {from.x, from.y, from.z, to.x, to.y, to.z});
      input.linkRadii.push_back(placed.radius);
      input.linkDirections.push_back(placed.bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
      input.linkEntities.push_back(id);
    };
    const bool starts = tileOf(link.mapFrom) == std::make_pair(tx, tz);
    if (starts)
      add(link.mapFrom, link.mapTo);
    // One that begins in another tile is not kept in this one, but Detour makes room for the joint where it ends: what
    // joinLongLinks needs in the tiles of both ends
    if (isLong(link) && (starts || tileOf(link.mapTo) == std::make_pair(tx, tz)))
      add(starts ? link.mapTo : link.mapFrom, starts ? link.mapFrom : link.mapTo);
  }

  const auto touches = [&](const glm::vec3 &from, const glm::vec3 &to) {
    return from.x <= high.x && to.x >= low.x && from.z <= high.z && to.z >= low.z;
  };
  std::vector<std::pair<Entity, const PlacedArea *>> boxes;
  for (const auto &[entity, area] : areas)
    if (touches(area.low, area.high))
      boxes.emplace_back(entity, &area);
  std::sort(boxes.begin(), boxes.end(), [](const auto &a, const auto &b) {
    return a.second->volume != b.second->volume ? a.second->volume > b.second->volume : a.first < b.first;
  });
  for (const auto &[entity, area] : boxes)
    input.areas.push_back({glm::inverse(area->box), kindOf(area->cost)});
  for (const auto &[entity, layers] : grounds) {
    const Terrain *terrain = components.tryGet<Terrain>(entity);
    const Transform *transform = components.tryGet<Transform>(entity);
    if (!terrain || !terrain->data || !transform)
      continue;
    const glm::vec3 half(terrain->size * 0.5f, 0.0f, terrain->size * 0.5f);
    if (!touches(transform->position - half, transform->position + half))
      continue;
    const int width = kTileVoxels + borderSize * 2;
    if (input.ground.empty())
      input.ground.assign(static_cast<size_t>(width) * width, {std::numeric_limits<float>::infinity(), 0});
    for (int z = 0; z < width; ++z)
      for (int x = 0; x < width; ++x) {
        const float atX = low.x + (static_cast<float>(x) + 0.5f) * voxel;
        const float atZ = low.z + (static_cast<float>(z) + 0.5f) * voxel;
        const std::optional<float> height = terrain::heightAt(*terrain, transform->position, atX, atZ);
        const int layer = height ? terrain::layerAt(*terrain, transform->position, atX, atZ) : -1;
        if (layer >= 0)
          input.ground[static_cast<size_t>(z) * width + x] = {*height, kindOf(layers[static_cast<size_t>(layer)])};
      }
  }
  return input;
}

NavigationSystem::Map::TileResult NavigationSystem::Map::installTile(TileData tile) {
  if (const dtTileRef old = mesh->getTileRefAt(tile.tx, tile.tz, 0)) {
    partLongLinks(static_cast<int>(mesh->decodePolyIdTile(static_cast<dtPolyRef>(old))));
    mesh->removeTile(old, nullptr, nullptr);
  }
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

NavigationSystem::Map::TileData NavigationSystem::Map::makeTile(const TileSettings &with, TileInput input) {
  TileData tile;
  tile.tx = input.tx;
  tile.tz = input.tz;
  tile.result = makeTile(with, input, tile);
  return tile;
}

NavigationSystem::Map::TileResult NavigationSystem::Map::makeTile(const TileSettings &with, TileInput &input,
                                                                  TileData &out) {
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
  if (!rcErodeWalkableArea(&context, config.walkableRadius, *compact))
    return TileResult::Failed;
  if (!input.areas.empty() || !input.ground.empty())
    markKinds(*compact, input);
  if (!rcBuildDistanceField(&context, *compact) ||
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
    if (polyMesh->areas[i] == RC_WALKABLE_AREA)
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

int NavigationSystem::Map::tileBitsOf() const {
  int bits = 0;
  while ((1 << bits) < mesh->getMaxTiles())
    ++bits;
  return bits;
}

size_t NavigationSystem::Map::polygonCount() const {
  size_t count = 0;
  for (int i = 0; i < mesh->getMaxTiles(); ++i)
    if (const dtMeshTile *tile = view().getTile(i); tile && tile->header)
      count += static_cast<size_t>(tile->header->polyCount);
  return count;
}

bool NavigationSystem::Map::joined(const dtMeshTile &tile, const dtPoly &link) {
  bool ends[2] = {false, false};
  for (unsigned int at = link.firstLink; at != DT_NULL_LINK; at = tile.links[at].next)
    if (tile.links[at].edge < 2)
      ends[tile.links[at].edge] = true;
  return ends[0] && ends[1];
}

void NavigationSystem::Map::markIslands() {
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

bool NavigationSystem::Map::locate(const glm::vec3 &p, float snap, bool mustBeOver, float below,
                                   Located &result) const {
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

void NavigationSystem::Map::queueTileAt(const glm::vec3 &point) {
  const std::pair<int, int> tile = tileOf(point);
  if (tile.first >= 0 && tile.second >= 0 && tile.first < tilesX && tile.second < tilesZ)
    queueTile(tile);
}

// Makes the tiles that wait, now
void NavigationSystem::Map::buildPending(WorkerPool &workers) {
  buildTiles(pending, workers);
  pending.clear();
  markIslands();
}

// Puts the tiles made on the other thread in the map, waiting for them or only if they are done
void NavigationSystem::Map::finishTiles(bool wait) {
  if (!making.valid() || (!wait && making.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
    return;
  for (TileData &tile : making.get())
    installTile(std::move(tile));
  joinLongLinks();
  makingCount = 0;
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
    queueLink(link);
    moved = true;
  }
  return moved;
}

bool NavigationSystem::Map::isLong(const PlacedLink &link) const {
  const std::pair<int, int> from = tileOf(link.mapFrom), to = tileOf(link.mapTo);
  return std::abs(from.first - to.first) > 1 || std::abs(from.second - to.second) > 1;
}

void NavigationSystem::Map::queueLink(const PlacedLink &link) {
  queueTileAt(link.mapFrom);
  if (isLong(link))
    queueTileAt(link.mapTo); // with room for it
}

void NavigationSystem::Map::syncLinks() {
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
    queueLink(placed);
  });
}

void NavigationSystem::Map::syncAreas() {
  const auto queueBox = [this](const glm::vec3 &low, const glm::vec3 &high) {
    for (const std::pair<int, int> &tile : tilesTouching(low, high))
      queueTile(tile);
  };
  for (auto it = areas.begin(); it != areas.end();) {
    const NavArea *area = components.tryGet<NavArea>(it->first);
    if (area && area->enabled && components.has<Transform>(it->first)) {
      ++it;
      continue;
    }
    queueBox(it->second.low, it->second.high);
    it = areas.erase(it);
  }
  components.forEachComponent<NavArea>([&](Entity entity, NavArea &area) {
    const Transform *transform = components.tryGet<Transform>(entity);
    if (!area.enabled || !transform)
      return;
    PlacedArea placed;
    placed.box = glm::scale(TransformSystem::calculateModelMatrix(*transform), glm::max(area.size, glm::vec3(0.01f)));
    placed.cost = usableCost(area.cost);
    placed.low = glm::vec3(std::numeric_limits<float>::max());
    placed.high = -placed.low;
    for (int corner = 0; corner < 8; ++corner) {
      const glm::vec3 at(placed.box * glm::vec4((corner & 1) ? 0.5f : -0.5f, (corner & 2) ? 0.5f : -0.5f,
                                                (corner & 4) ? 0.5f : -0.5f, 1.0f));
      placed.low = glm::min(placed.low, at);
      placed.high = glm::max(placed.high, at);
    }
    placed.volume = std::abs(glm::determinant(glm::mat3(placed.box)));
    if (!std::isfinite(glm::dot(placed.low, placed.low) + glm::dot(placed.high, placed.high)) ||
        !(placed.volume > 1e-9f))
      return;
    const auto had = areas.find(entity);
    if (had != areas.end()) {
      const PlacedArea &old = had->second;
      float moved = 0.0f;
      for (int column = 0; column < 4; ++column)
        moved = std::max(moved, glm::distance(old.box[column], placed.box[column]));
      if (old.cost == placed.cost && moved <= kLinkMoved)
        return;
      queueBox(old.low, old.high);
    }
    addCost(placed.cost);
    areas[entity] = placed;
    queueBox(placed.low, placed.high);
  });

  const auto queueGround = [&](Entity entity) {
    const Terrain *terrain = components.tryGet<Terrain>(entity);
    const Transform *transform = components.tryGet<Transform>(entity);
    if (!terrain || !transform)
      return; // gone, and its ground with it: whoever took it away has the map made again
    const glm::vec3 half(terrain->size * 0.5f, 0.0f, terrain->size * 0.5f);
    queueBox(transform->position - half, transform->position + half);
  };
  for (auto it = grounds.begin(); it != grounds.end();)
    it = components.has<Terrain>(it->first) ? std::next(it) : grounds.erase(it);
  components.forEachComponent<Terrain>([&](Entity entity, Terrain &terrain) {
    LayerCosts layers;
    for (size_t i = 0; i < layers.size(); ++i)
      layers[i] = usableCost(terrain.layers[i].navCost);
    const auto had = grounds.find(entity);
    const bool plain = std::all_of(layers.begin(), layers.end(), [](float cost) { return cost == 1.0f; });
    if (had == grounds.end() ? plain : had->second == layers)
      return;
    if (plain) {
      grounds.erase(had);
    } else {
      for (const float cost : layers)
        addCost(cost);
      grounds[entity] = layers;
    }
    queueGround(entity);
  });
}

// The number of the kind of ground with that cost, or with the nearest there is
unsigned char NavigationSystem::Map::kindOf(float cost) const {
  const auto nearest = std::min_element(costs.begin(), costs.end(), [cost](float a, float b) {
    return std::abs(std::log(a / cost)) < std::abs(std::log(b / cost));
  });
  return static_cast<unsigned char>(nearest - costs.begin());
}

void NavigationSystem::Map::addCost(float cost) {
  if (std::find(costs.begin(), costs.end(), cost) != costs.end() || costs.size() > kMaxKinds)
    return;
  costs.push_back(cost);
  applyCosts();
}

void NavigationSystem::Map::applyCosts() {
  // Detour takes the straight line to the goal, at a cost of 1, for the least that is left of a way: with ground
  // cheaper than that it would miss the best one, so the cheapest there is counts as 1
  const float least = *std::min_element(costs.begin(), costs.end());
  for (size_t kind = 0; kind < costs.size(); ++kind)
    for (dtQueryFilter *each : {&filter, crowd->getEditableFilter(0), crowd->getEditableFilter(kFilterNoLinks)})
      each->setAreaCost(static_cast<int>(kind), costs[kind] / least);
}

// ---- Long links ----

namespace {
// (Detour gives out its tiles to read only, and has nothing of its own to join two that are not side by side)
dtMeshTile *tileToChange(const dtNavMesh &mesh, unsigned int index) {
  return const_cast<dtMeshTile *>(mesh.getTile(static_cast<int>(index)));
}

bool addLink(dtMeshTile &tile, dtPoly &poly, dtPolyRef to, unsigned char edge) {
  const unsigned int index = tile.linksFreeList;
  if (index == DT_NULL_LINK)
    return false;
  dtLink &link = tile.links[index];
  tile.linksFreeList = link.next;
  link.ref = to;
  link.edge = edge;
  link.side = 0xff;
  link.bmin = link.bmax = 0;
  link.next = poly.firstLink;
  poly.firstLink = index;
  return true;
}

void dropLink(dtMeshTile &tile, dtPoly &poly, dtPolyRef to) {
  for (unsigned int *at = &poly.firstLink; *at != DT_NULL_LINK; at = &tile.links[*at].next) {
    const unsigned int index = *at;
    if (tile.links[index].ref != to)
      continue;
    *at = tile.links[index].next;
    tile.links[index].next = tile.linksFreeList;
    tile.linksFreeList = index;
    return;
  }
}
} // namespace

void NavigationSystem::Map::partLongLinks(int tile) {
  const auto parted = std::remove_if(longJoints.begin(), longJoints.end(), [&](const LongJoint &joint) {
    unsigned int salt, nearTile, farTile, connection, landing;
    mesh->decodePolyId(joint.connection, salt, nearTile, connection);
    mesh->decodePolyId(joint.landing, salt, farTile, landing);
    if (static_cast<int>(nearTile) != tile && static_cast<int>(farTile) != tile)
      return false;
    dtMeshTile &from = *tileToChange(view(), nearTile), &to = *tileToChange(view(), farTile);
    dropLink(from, from.polys[connection], joint.landing);
    dropLink(to, to.polys[landing], joint.connection);
    return true;
  });
  longJoints.erase(parted, longJoints.end());
}

void NavigationSystem::Map::joinLongLinks() {
  for (const auto &[entity, link] : links) {
    if (!isLong(link))
      continue; // Detour's own
    const std::pair<int, int> nearTile = tileOf(link.mapFrom);
    const dtMeshTile *found = view().getTileAt(nearTile.first, nearTile.second, 0);
    if (!found || !found->header)
      continue;
    const dtPolyRef foundBase = mesh->getPolyRefBase(found);
    dtMeshTile &from = *tileToChange(view(), mesh->decodePolyIdTile(foundBase));
    const dtOffMeshConnection *end = from.offMeshCons + from.header->offMeshConCount;
    const dtOffMeshConnection *connection = from.offMeshCons;
    while (connection != end && connection->userId != static_cast<unsigned int>(entity))
      ++connection;
    if (connection == end)
      continue;
    dtPoly &way = from.polys[connection->poly];
    if (way.firstLink == DT_NULL_LINK || joined(from, way))
      continue; // no ground at its near end; or done

    // The ground nearest to the far end, as Detour looks for it: within its radius, and a step up or down
    const glm::vec3 to = glm::make_vec3(&connection->pos[3]), reach(connection->rad, 0.0f, connection->rad);
    const float step = static_cast<float>(walkableClimb) * voxelHeight;
    float best = std::numeric_limits<float>::max();
    glm::vec3 place(0.0f);
    dtPolyRef landing = 0;
    for (const auto &[tx, tz] : tilesTouching(to - reach, to + reach)) {
      const dtMeshTile *tile = view().getTileAt(tx, tz, 0);
      for (int p = 0; tile && tile->header && p < tile->header->polyCount; ++p) {
        if (tile->polys[p].getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
          continue;
        const dtPolyRef ref = mesh->getPolyRefBase(tile) | static_cast<dtPolyRef>(p);
        glm::vec3 closest;
        if (dtStatusFailed(query->closestPointOnPoly(ref, glm::value_ptr(to), glm::value_ptr(closest), nullptr)))
          continue;
        const glm::vec3 off = closest - to;
        if (off.x * off.x + off.z * off.z > connection->rad * connection->rad || std::abs(off.y) > step ||
            glm::dot(off, off) >= best)
          continue;
        best = glm::dot(off, off);
        place = closest;
        landing = ref;
      }
    }
    if (!landing)
      continue;
    const dtPolyRef own = foundBase | static_cast<dtPolyRef>(connection->poly);
    dtMeshTile &farther = *tileToChange(view(), mesh->decodePolyIdTile(landing));
    if (!addLink(from, way, landing, 1))
      continue;
    dtVcopy(&from.verts[way.verts[1] * 3], glm::value_ptr(place));
    if (link.bidirectional && !addLink(farther, farther.polys[mesh->decodePolyIdPoly(landing)], own, 0xff)) {
      dropLink(from, way, landing); // no room there (its ground is in a tile beside that of its end): not half a link
      LOG_W("[Navigation] The NavLink of entity %d finds no room at its far end: too many end there", entity);
      continue;
    }
    longJoints.push_back({own, landing});
  }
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
