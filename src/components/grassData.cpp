#include "components/grassData.h"
#include "foundation/logger.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace {
std::atomic<uint64_t> g_edits{0};

constexpr char kMagic[4] = {'K', 'G', 'R', 'S'};
constexpr uint32_t kVersion = 1;
constexpr int kFarthestCell = 1 << 20; // floats have no centimeters beyond

bool finite(const glm::vec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
uint16_t to16(float share) { return static_cast<uint16_t>(std::lround(glm::clamp(share, 0.0f, 1.0f) * 65535.0f)); }
uint8_t to8(float share) { return static_cast<uint8_t>(std::lround(glm::clamp(share, 0.0f, 1.0f) * 255.0f)); }

glm::ivec3 cellOf(const glm::vec3 &at) {
  const glm::vec3 far(static_cast<float>(kFarthestCell));
  return glm::ivec3(glm::clamp(glm::floor(at / GrassData::kCell), -far, far));
}

GrassTuft pack(const GrassData::Plant &plant, const glm::ivec3 &cell) {
  const glm::vec3 in = plant.at / GrassData::kCell - glm::vec3(cell);
  const float length = glm::length(plant.normal);
  const glm::vec3 normal = length > 1e-6f ? plant.normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
  return {to16(in.x),
          to16(in.y),
          to16(in.z),
          to16(plant.height / GrassData::kTallest),
          to8(plant.color.r),
          to8(plant.color.g),
          to8(plant.color.b),
          to8(plant.spread / GrassData::kWidest),
          to8(normal.x * 0.5f + 0.5f),
          to8(normal.z * 0.5f + 0.5f),
          plant.seed};
}

GrassData::Plant unpack(const GrassTuft &tuft, const glm::ivec3 &cell) {
  GrassData::Plant plant;
  plant.at = (glm::vec3(cell) + glm::vec3(tuft.x, tuft.y, tuft.z) / 65535.0f) * GrassData::kCell;
  const float x = tuft.normalX / 127.5f - 1.0f, z = tuft.normalZ / 127.5f - 1.0f;
  plant.normal = glm::normalize(glm::vec3(x, std::sqrt(std::max(1.0f - x * x - z * z, 0.0f)) + 1e-4f, z));
  plant.color = glm::vec3(tuft.red, tuft.green, tuft.blue) / 255.0f;
  plant.height = tuft.height / 65535.0f * GrassData::kTallest;
  plant.spread = tuft.spread / 255.0f * GrassData::kWidest;
  plant.seed = tuft.seed;
  return plant;
}

bool inside(const glm::vec3 &at, const glm::vec3 &low, const glm::vec3 &high) {
  return glm::all(glm::greaterThanEqual(at, low)) && glm::all(glm::lessThanEqual(at, high));
}

// Calls `found` with each cell that a box reaches
template <typename Cells, typename Found>
void eachCell(Cells &cells, const glm::vec3 &low, const glm::vec3 &high, Found found) {
  if (!finite(low) || !finite(high))
    return;
  const glm::ivec3 first = cellOf(low), last = cellOf(high);
  for (auto it = cells.lower_bound(glm::ivec3(first.x, INT32_MIN, INT32_MIN));
       it != cells.end() && it->first.x <= last.x;) {
    const auto here = it++; // `found` may take it away
    const glm::ivec3 &place = here->first;
    if (place.y >= first.y && place.y <= last.y && place.z >= first.z && place.z <= last.z)
      found(here);
  }
}
} // namespace

GrassData::GrassData() { touch(); }

void GrassData::touch() { edit = ++g_edits; }

void GrassData::put(const glm::ivec3 &place, std::vector<GrassTuft> tufts) {
  const auto old = m_cells.find(place);
  if (old != m_cells.end())
    m_count -= old->second->tufts.size();
  if (tufts.empty()) {
    if (old != m_cells.end())
      m_cells.erase(old);
    return;
  }
  std::stable_sort(tufts.begin(), tufts.end(), [](const GrassTuft &a, const GrassTuft &b) { return a.seed < b.seed; });
  auto cell = std::make_shared<GrassCell>();
  cell->low = glm::vec3(1e30f), cell->high = glm::vec3(-1e30f);
  for (const GrassTuft &tuft : tufts) {
    const glm::vec3 at = (glm::vec3(place) + glm::vec3(tuft.x, tuft.y, tuft.z) / 65535.0f) * kCell;
    // As far as grass.vert takes a blade: it leans up to 1.3 of its height besides the slope's 0.3, and those at the
    // side of the tuft start lower or higher on a slope
    const float tall = tuft.height / 65535.0f * kTallest * 1.2f, wide = tuft.spread / 255.0f * kWidest;
    const glm::vec2 slope = glm::vec2(tuft.normalX, tuft.normalZ) / 127.5f - 1.0f;
    const float around = wide + tall * 1.6f;
    const float beside = wide * glm::length(slope) / std::sqrt(std::max(1.0f - glm::dot(slope, slope), 0.04f));
    cell->low = glm::min(cell->low, at - glm::vec3(around, beside, around));
    cell->high = glm::max(cell->high, at + glm::vec3(around, tall + beside, around));
  }
  cell->tufts = std::move(tufts);
  cell->edit = ++g_edits;
  m_count += cell->tufts.size();
  m_cells[place] = std::move(cell);
}

void GrassData::add(const std::vector<Plant> &plants) {
  std::map<glm::ivec3, std::vector<GrassTuft>, ByPlace> added;
  for (const Plant &plant : plants) {
    if (!finite(plant.at) || !finite(plant.normal) || !finite(plant.color) || !std::isfinite(plant.height) ||
        !std::isfinite(plant.spread) || plant.height <= 0.0f)
      continue;
    const glm::ivec3 place = cellOf(plant.at);
    added[place].push_back(pack(plant, place));
  }
  bool any = false;
  for (auto &[place, tufts] : added) {
    // What is there stays: a full cell takes no more, and one that fills up takes some from all over it
    const auto old = m_cells.find(place);
    const size_t room = kMostInCell - (old != m_cells.end() ? old->second->tufts.size() : 0);
    if (room == 0)
      continue;
    if (tufts.size() > room) {
      std::stable_sort(tufts.begin(), tufts.end(),
                       [](const GrassTuft &a, const GrassTuft &b) { return a.seed < b.seed; });
      tufts.resize(room);
    }
    if (old != m_cells.end())
      tufts.insert(tufts.begin(), old->second->tufts.begin(), old->second->tufts.end());
    put(place, std::move(tufts));
    any = true;
  }
  if (any)
    touch();
}

void GrassData::change(const glm::vec3 &low, const glm::vec3 &high, const std::function<Change(Plant &)> &change) {
  std::vector<Plant> changed; // to be put back, maybe in another cell
  std::vector<std::pair<glm::ivec3, std::vector<GrassTuft>>> left;
  eachCell(m_cells, low, high, [&](Cells::iterator it) {
    std::vector<GrassTuft> kept;
    for (const GrassTuft &tuft : it->second->tufts) {
      Plant plant = unpack(tuft, it->first);
      const Change what = inside(plant.at, low, high) ? change(plant) : Change::None;
      if (what == Change::None)
        kept.push_back(tuft);
      else if (what == Change::Changed)
        changed.push_back(plant);
    }
    if (kept.size() != it->second->tufts.size())
      left.emplace_back(it->first, std::move(kept));
  });
  if (left.empty())
    return;
  for (auto &[place, tufts] : left)
    put(place, std::move(tufts));
  touch();
  add(changed);
}

void GrassData::visit(const glm::vec3 &low, const glm::vec3 &high,
                      const std::function<void(const Plant &)> &visit) const {
  eachCell(m_cells, low, high, [&](Cells::const_iterator it) {
    for (const GrassTuft &tuft : it->second->tufts)
      if (const Plant plant = unpack(tuft, it->first); inside(plant.at, low, high))
        visit(plant);
  });
}

std::optional<GrassData> GrassData::read(const std::string &file) {
  std::ifstream in(file, std::ios::binary | std::ios::ate);
  if (!in) {
    LOG_W("[Grass] Cannot open %s", file.c_str());
    return std::nullopt;
  }
  uint64_t left = static_cast<uint64_t>(in.tellg());
  in.seekg(0);
  const auto take = [&](void *to, uint64_t bytes) {
    if (bytes > left)
      return false;
    left -= bytes;
    return static_cast<bool>(in.read(static_cast<char *>(to), static_cast<std::streamsize>(bytes)));
  };
  char magic[4] = {};
  uint32_t version = 0, cells = 0;
  bool good = take(magic, 4) && std::memcmp(magic, kMagic, 4) == 0 && take(&version, 4) && version == kVersion &&
              take(&cells, 4);
  GrassData data;
  for (uint32_t i = 0; good && i < cells; ++i) {
    int32_t place[3] = {};
    uint32_t count = 0;
    good = take(place, sizeof(place)) && take(&count, 4) && count <= kMostInCell && count * sizeof(GrassTuft) <= left;
    for (int32_t each : place)
      good = good && std::abs(static_cast<int64_t>(each)) <= kFarthestCell;
    if (!good)
      break;
    std::vector<GrassTuft> tufts(count);
    good = take(tufts.data(), count * sizeof(GrassTuft));
    if (good)
      data.put(glm::ivec3(place[0], place[1], place[2]), std::move(tufts));
  }
  if (!good || left != 0) {
    LOG_W("[Grass] %s is not a grass file", file.c_str());
    return std::nullopt;
  }
  return data;
}

bool GrassData::write(const std::string &file) const {
  std::error_code error;
  std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
  const std::string temporary = file + ".tmp"; // a write cut short leaves the file that was there
  {
    std::ofstream out(temporary, std::ios::binary);
    const uint32_t cells = static_cast<uint32_t>(m_cells.size());
    out.write(kMagic, 4);
    out.write(reinterpret_cast<const char *>(&kVersion), 4);
    out.write(reinterpret_cast<const char *>(&cells), 4);
    for (const auto &[at, cell] : m_cells) {
      const int32_t place[3] = {at.x, at.y, at.z};
      const uint32_t count = static_cast<uint32_t>(cell->tufts.size());
      out.write(reinterpret_cast<const char *>(place), sizeof(place));
      out.write(reinterpret_cast<const char *>(&count), 4);
      out.write(reinterpret_cast<const char *>(cell->tufts.data()),
                static_cast<std::streamsize>(count * sizeof(GrassTuft)));
    }
    out.flush();
    if (!out) {
      LOG_E("[Grass] Cannot write %s", file.c_str());
      return false;
    }
  }
  std::filesystem::rename(temporary, file, error);
  if (error) {
    LOG_E("[Grass] Cannot write %s: %s", file.c_str(), error.message().c_str());
    return false;
  }
  return true;
}
