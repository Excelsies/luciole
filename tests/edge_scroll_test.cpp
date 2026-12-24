#include "core/timer_manager.h"
#include "test_check.h"
#include "ui/controls/edge_scroll.h"

#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

namespace {
  using Clock = std::chrono::steady_clock;

  // Seconds until `done`, with the timers running, and two at most.
  double run(const std::function<bool()>& done) {
    const auto start = Clock::now();
    const auto passed = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    while (!done() && passed() < 2) {
      TimerManager::instance().tick();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return passed();
  }

  void measuresWhatIsPast() {
    TEST_CHECK(EdgeScroll::past(-3, 100) == -3 && EdgeScroll::past(0, 100) == 0);
    TEST_CHECK(EdgeScroll::past(100, 100) == 0 && EdgeScroll::past(107, 100) == 7);
  }

  void goesOnWhilePast() {
    EdgeScroll scroll;
    float x = 0;
    float y = 0;
    const auto add = [&](float byX, float byY) {
      x += byX;
      y += byY;
    };
    scroll.drag(0, 0, add);
    TEST_CHECK(!scroll.active());
    scroll.drag(0, 40, add);
    TEST_CHECK(scroll.active() && y == 0);
    const double time = run([&] { return y >= 60; });
    // Whatever the machine is busy with, it is not faster than its speed, and does not stop by itself.
    const double speed = EdgeScroll::kSlowest + (40 * EdgeScroll::kFaster);
    TEST_CHECK(x == 0 && y >= 60 && y <= speed * time * 1.05);
    // The other way at once, without waiting for the pointer to come back.
    scroll.drag(-10, -1, add);
    const float highest = y;
    (void)run([&] { return y < highest - 5; });
    TEST_CHECK(x < 0 && y < highest);
    scroll.drag(0, 0, add);
    TEST_CHECK(!scroll.active() && TimerManager::instance().pollTimeoutMs() == -1);
  }

  void stopsFromInside() {
    EdgeScroll scroll;
    int calls = 0;
    scroll.drag(5, 0, [&](float, float) {
      ++calls;
      scroll.stop();
    });
    (void)run([&] { return calls > 0; });
    std::this_thread::sleep_for(EdgeScroll::kInterval * 2);
    TimerManager::instance().tick();
    TEST_CHECK(calls == 1 && !scroll.active());
  }

  // A pause, of a busy machine for one, is not made up for.
  void doesNotLeap() {
    EdgeScroll scroll;
    float most = 0;
    scroll.drag(0, 1e6F, [&](float, float by) { most = std::max(most, by); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    (void)run([&] { return most > 0; });
    TEST_CHECK(most <= EdgeScroll::kFastest * 0.051F);
  }
} // namespace

int main() {
  measuresWhatIsPast();
  goesOnWhilePast();
  stopsFromInside();
  doesNotLeap();
  return 0;
}
