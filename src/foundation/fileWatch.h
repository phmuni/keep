#pragma once
// Tells when files were written, looking at them on another thread: asking the system about a hundred files takes
// milliseconds where an antivirus looks at each, which a frame would show as a hitch.

#include <cstdint>
#include <future>
#include <map>
#include <string>
#include <vector>

class FileWatch {
public:
  // Starts a look at `files` and at what `folder` holds, unless one is under way. True when the last look to finish
  // found something else than the one before it: a file written, come, gone, or asked about for the first time.
  bool poll(std::vector<std::string> files, std::string folder = {});

private:
  struct Seen {
    int64_t time = 0; // 0: not there
    uint64_t size = 0;
    bool operator==(const Seen &other) const { return time == other.time && size == other.size; }
  };
  using Look = std::map<std::string, Seen>;
  static Look look(const std::vector<std::string> &files, const std::string &folder);

  Look m_last;
  std::future<Look> m_look;
};
