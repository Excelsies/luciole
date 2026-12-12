#include "test_check.h"
#include "thumbnails/highlighter_delay.h"

#include <chrono>
#include <glib.h>
#include <memory>
#include <print>

// The wait before the external highlighter starts: one start at most, only after the delay, and nothing left behind.
namespace {
  using luciole::HighlighterDelay;
  using namespace std::chrono_literals;

  constexpr auto kDelay = 10ms;

  // Runs the main context until a timer that was set after everything armed so far has fired: a start that was
  // dropped has not run by then, and one that waits for the delay has.
  void pumpPast() {
    bool passed = false;
    const guint source = g_timeout_add(
        static_cast<guint>(5 * kDelay.count()),
        [](gpointer flag) -> gboolean {
          *static_cast<bool*>(flag) = true;
          return G_SOURCE_REMOVE;
        },
        &passed
    );
    TEST_CHECK(source != 0);
    while (!passed) {
      g_main_context_iteration(nullptr, TRUE);
    }
  }

  void aStartRunsOnceAfterTheDelay() {
    HighlighterDelay delay(kDelay);
    int ran = 0;
    delay.arm([&] { ++ran; });
    TEST_CHECK(delay.pending() && ran == 0);
    pumpPast();
    TEST_CHECK(ran == 1 && !delay.pending());
    pumpPast();
    TEST_CHECK(ran == 1); // one-shot: nothing runs at rest
  }

  void armingAgainDropsTheStartThatWaited() {
    HighlighterDelay delay(kDelay);
    int ran = 0;
    int last = -1;
    for (int i = 0; i < 50; ++i) {
      delay.arm([&, i] {
        ++ran;
        last = i;
      });
    }
    TEST_CHECK(ran == 0 && delay.pending());
    pumpPast();
    TEST_CHECK(ran == 1 && last == 49 && !delay.pending());
  }

  void cancellingAndDestroyingDropTheStart() {
    int ran = 0;
    {
      HighlighterDelay delay(kDelay);
      delay.arm([&] { ++ran; });
      delay.cancel();
      TEST_CHECK(!delay.pending());
      pumpPast();
      TEST_CHECK(ran == 0);
    }
    {
      HighlighterDelay delay(kDelay);
      delay.arm([&] { ++ran; });
    }
    pumpPast();
    TEST_CHECK(ran == 0);
  }

  void aStartMayDestroyItsDelayOrArmItAgain() {
    int ran = 0;
    auto delay = std::make_unique<HighlighterDelay>(kDelay);
    delay->arm([&] {
      delay.reset();
      ++ran;
    });
    pumpPast();
    TEST_CHECK(ran == 1 && delay == nullptr);
    HighlighterDelay again(kDelay);
    again.arm([&] { again.arm([&] { ran += 10; }); });
    pumpPast();
    pumpPast();
    TEST_CHECK(ran == 11 && !again.pending());
  }
} // namespace

int main() {
  aStartRunsOnceAfterTheDelay();
  armingAgainDropsTheStartThatWaited();
  cancellingAndDestroyingDropTheStart();
  aStartMayDestroyItsDelayOrArmItAgain();
  std::println("highlighter-delay: all checks passed");
  return 0;
}
