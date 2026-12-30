#include "foundation/fileWatch.h"

#include <chrono>
#include <filesystem>
#include <utility>

namespace fs = std::filesystem;

FileWatch::Look FileWatch::look(const std::vector<std::string> &files, const std::string &folder) {
  Look result;
  const auto seen = [](const auto &file) {
    Seen now;
    std::error_code error;
    if (const auto time = fs::last_write_time(file, error); !error)
      now.time = static_cast<int64_t>(time.time_since_epoch().count());
    if (const auto size = fs::file_size(file, error); !error)
      now.size = static_cast<uint64_t>(size);
    return now;
  };
  for (const std::string &file : files)
    result.emplace(file, seen(file));
  std::error_code error;
  if (!folder.empty())
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
      result.emplace(it->path().u8string(), seen(it->path()));
  return result;
}

bool FileWatch::poll(std::vector<std::string> files, std::string folder) {
  bool changed = false;
  if (m_look.valid()) {
    if (m_look.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return false;
    Look now = m_look.get();
    changed = now != m_last;
    m_last = std::move(now);
  }
  m_look = std::async(std::launch::async,
                      [files = std::move(files), folder = std::move(folder)] { return look(files, folder); });
  return changed;
}
