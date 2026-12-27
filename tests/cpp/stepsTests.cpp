// The tests' own waits (testing.h): a limit in frames is also one in the time they take at 60 a second.

#include "testing.h"
#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>

TEST_CASE(steps_wait_is_over_with_both_its_frames_and_their_time) {
  const uint64_t now = SDL_GetTicks();
  CHECK(testing::overdue(0, 0, now));
  CHECK(!testing::overdue(60000, 60000, now)); // the frames went by, but not the thousand seconds
  steps.realTime(300);
  steps.step(0, [now] {
    CHECK(testing::overdue(12, 12, now)); // 200 ms
    CHECK(!testing::overdue(11, 12, now));
  });
}

// Many more frames than the limit go by before the condition holds
TEST_CASE(steps_until_waits_for_the_time_of_its_frames) {
  auto start = std::make_shared<uint64_t>(0);
  steps.step(1, [start] { *start = SDL_GetTicks(); });
  steps.until([start] { return SDL_GetTicks() - *start >= 500; }, "half a second", 60);
}
