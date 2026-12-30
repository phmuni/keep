// FileWatch: tells when one of its files was written, without the caller waiting for the disk.

#include "foundation/fileWatch.h"
#include "testing.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
// What the look that starts now finds, compared with the one before it
bool changedNow(FileWatch &watch, const std::vector<std::string> &files, const std::string &folder) {
  watch.poll(files, folder); // takes in the one under way, if it finished, and starts another
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  return watch.poll(files, folder);
}
} // namespace

TEST_CASE(file_watch_sees_files_written_come_and_go) {
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "keep_file_watch_test";
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder / "inside");
  const std::string file = (folder / "one.txt").string(), inside = (folder / "inside").string();
  std::ofstream(file) << "a";

  FileWatch watch;
  CHECK(!watch.poll({file}, inside)); // the first look has only started
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(watch.poll({file}, inside)); // all is new the first time
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(!changedNow(watch, {file}, inside));

  const auto pause = std::chrono::milliseconds(100);
  std::this_thread::sleep_for(pause);
  std::ofstream(file) << "longer";
  CHECK(changedNow(watch, {file}, inside));
  std::this_thread::sleep_for(pause);
  CHECK(!changedNow(watch, {file}, inside));
  std::this_thread::sleep_for(pause);
  std::ofstream(folder / "inside" / "two.txt") << "b"; // in the folder
  CHECK(changedNow(watch, {file}, inside));
  std::this_thread::sleep_for(pause);
  std::filesystem::remove(file);
  CHECK(changedNow(watch, {file}, inside));
  std::filesystem::remove_all(folder);
}
