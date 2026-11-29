#include "test_check.h"
#include "thumbnails/provider_process.h"

#include <chrono>
#include <fcntl.h>
#include <print>
#include <unistd.h>

// A helper that is stopped for taking too long says so, apart from one that fails.
namespace {
  void timeLimitIsTold() {
    const int input = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    TEST_CHECK(input >= 0);
    const auto slow = luciole::runProviderProcess(
        {"sleep", "20"}, input, nullptr, 8U * 1024U * 1024U, 0, -1, std::chrono::milliseconds(150)
    );
    TEST_CHECK(!slow && slow.error() == luciole::kProviderTimedOut);
    const auto failing = luciole::runProviderProcess({"false"}, input, nullptr);
    TEST_CHECK(!failing && failing.error() != luciole::kProviderTimedOut);
    ::close(input);
  }

  // A helper that burns CPU past the CPU limit, well inside the wall-clock limit, is told as timed out too.
  void cpuLimitIsTold() {
    const int input = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    TEST_CHECK(input >= 0);
    const auto spinning = luciole::runProviderProcess(
        {"sh", "-c", "while :; do :; done"}, input, nullptr, 8U * 1024U * 1024U, 0, -1, std::chrono::seconds(30)
    );
    TEST_CHECK(!spinning && spinning.error() == luciole::kProviderTimedOut);
    ::close(input);
  }
} // namespace

int main() {
  timeLimitIsTold();
  cpuLimitIsTold();
  std::println("provider-timeout: all checks passed");
  return 0;
}
