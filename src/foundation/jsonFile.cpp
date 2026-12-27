#include "foundation/jsonFile.h"

#include "foundation/logger.h"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {
using json = nlohmann::ordered_json;

constexpr size_t kLineWidth = 110; // what fits on one line (the save layout)

// The one-line form of an object or array: `{ "clip": "Idle", "at": 0 }`, `[1, 2]`. Numbers are written as the
// shortest text that reads back as the same value (nlohmann's dump), so nothing is rounded.
std::string flatText(const json &value) {
  if (value.is_object()) {
    if (value.empty())
      return "{}";
    std::string text = "{ ";
    bool first = true;
    for (auto it = value.begin(); it != value.end(); ++it) {
      text += (first ? "" : ", ") + nlohmann::json(it.key()).dump() + ": " + flatText(it.value());
      first = false;
    }
    return text + " }";
  }
  if (value.is_array()) {
    if (value.empty())
      return "[]";
    std::string text = "[";
    bool first = true;
    for (const json &item : value) {
      text += (first ? "" : ", ") + flatText(item);
      first = false;
    }
    return text + "]";
  }
  return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

// Writes `value`, which starts at `column` of its line: on one line when that fits, otherwise one member or item a
// line, indented two spaces per `depth`
void writeValue(std::string &out, const json &value, size_t column, size_t depth) {
  if ((value.is_object() || value.is_array()) && !value.empty()) {
    const std::string line = flatText(value);
    if (column + line.size() <= kLineWidth) {
      out += line;
      return;
    }
    const std::string pad((depth + 1) * 2, ' ');
    const bool object = value.is_object();
    out += object ? "{\n" : "[\n";
    bool first = true;
    if (object) {
      for (auto it = value.begin(); it != value.end(); ++it) {
        out += (first ? "" : ",\n") + pad;
        const std::string key = nlohmann::json(it.key()).dump() + ": ";
        out += key;
        writeValue(out, it.value(), pad.size() + key.size(), depth + 1);
        first = false;
      }
    } else {
      for (const json &item : value) {
        out += (first ? "" : ",\n") + pad;
        writeValue(out, item, pad.size(), depth + 1);
        first = false;
      }
    }
    out += "\n" + std::string(depth * 2, ' ') + (object ? "}" : "]");
    return;
  }
  out += value.dump(-1, ' ', false, json::error_handler_t::replace);
}
} // namespace

bool JsonFile::write(const std::string &diskPath, const nlohmann::json &data) {
  return writeText(diskPath, data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + '\n');
}

bool JsonFile::writeText(const std::string &diskPath, const std::string &text) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path target(diskPath);
  if (target.has_parent_path())
    fs::create_directories(target.parent_path(), ec);
  const std::string tmp = diskPath + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary);
    if (!out || !(out << text)) {
      LOG_W("[File] Cannot write %s", diskPath.c_str());
      fs::remove(tmp, ec);
      return false;
    }
    out.flush();
    if (!out) {
      LOG_W("[File] Cannot flush %s", diskPath.c_str());
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, target, ec);
  if (ec) {
    LOG_W("[File] Cannot rename %s to %s: %s", tmp.c_str(), diskPath.c_str(), ec.message().c_str());
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string JsonFile::compact(const json &value) {
  std::string out;
  writeValue(out, value, 0, 0);
  return out + "\n";
}
