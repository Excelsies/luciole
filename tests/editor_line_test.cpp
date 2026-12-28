#include "core/deferred_call.h"
#include "test_check.h"
#include "ui/controls/editor_line.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The line in which an editor's keys and commands stand: their order, whatever they wait for, and what becomes of them
// when that does not come.
namespace {
  using luciole::EditorLine;
  using Turn = EditorLine::Turn;

  void round() {
    TimerManager::instance().tick();
    for (auto& call : DeferredCall::takePending()) {
      call();
    }
  }

  bool timerRuns() { return TimerManager::instance().pollTimeoutMs() >= 0; }

  constexpr std::chrono::milliseconds kPatience{300};

  struct Rig {
    std::string done; // the keys, and the commands as other letters
    std::size_t dropped = 0;
    bool focused = true;
    std::optional<EditorLine> line{std::in_place, kPatience};

    Rig() {
      line->onKey = [this](const EditorLine::Key& key) {
        TEST_CHECK(line->gives() && line->turn().valid());
        done += focused ? static_cast<char>(key.sym) : '-';
        return focused;
      };
      line->onGivenUp = [this](std::size_t count) { dropped += count; };
    }
    // As the owner does: at once unless the line keeps it.
    void key(char c) {
      if (!line->keeps({.sym = static_cast<std::uint32_t>(c), .pressed = true})) {
        done += c;
      }
    }
    void drain() {
      for (int i = 0; i < 50; ++i) {
        round();
      }
    }
  };

  void doesAtOnceWhileNothingWaits() {
    Rig rig;
    rig.key('a');
    TEST_CHECK(rig.done == "a" && rig.line->idle() && !timerRuns());
    bool ran = false;
    rig.line->run([&](const Turn& turn) { ran = turn.valid() && !rig.line->idle(); });
    TEST_CHECK(ran && rig.line->idle() && DeferredCall::takePending().empty());
  }

  void keepsTheOrder() {
    Rig rig;
    std::optional<Turn> held;
    rig.line->run([&](Turn turn) { held = std::move(turn); });
    rig.key('a');
    rig.line->run([&](Turn turn) {
      rig.done += 'R';
      held = std::move(turn);
    });
    rig.key('b');
    rig.drain();
    TEST_CHECK(rig.done.empty() && rig.line->waits());
    // The turn is as long as the last copy of it, and is the one there is.
    auto copy = std::optional(rig.line->turn());
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done.empty() && copy->valid());
    copy.reset();
    TEST_CHECK(rig.done.empty()); // from the main loop only
    rig.key('c');
    rig.drain();
    TEST_CHECK(rig.done == "aR" && held->valid());
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done == "aRbc" && rig.line->idle() && rig.dropped == 0 && !timerRuns());

    // What goes on with something else comes before what waits.
    held = rig.line->turn();
    rig.key('d');
    held.reset();
    held = rig.line->turn();
    rig.drain();
    TEST_CHECK(rig.done == "aRbc");
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done == "aRbcd");

    // A key whose turn it is may have to wait itself, with all after it.
    rig.line->onKey = [&](const EditorLine::Key& key) {
      if (key.sym == 'w' && !held) {
        held = rig.line->turn();
      } else {
        rig.done += static_cast<char>(key.sym);
      }
      return true;
    };
    auto before = std::optional(rig.line->turn());
    rig.key('w');
    rig.key('x');
    before.reset();
    rig.drain();
    TEST_CHECK(rig.done == "aRbcd" && held);
    rig.line->give({.sym = 'w', .pressed = true});
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done == "aRbcdwx" && rig.line->idle());

    // A key that is given back comes to whoever offers all of them to the line, and is not kept again.
    rig.line->onKey = [&](const EditorLine::Key& key) {
      TEST_CHECK(!rig.line->keeps(key));
      rig.done += static_cast<char>(key.sym);
      return true;
    };
    held = rig.line->turn();
    rig.key('y');
    rig.key('z');
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done == "aRbcdwxyz" && rig.line->idle());
  }

  void givesUp() {
    Rig rig;
    auto held = std::optional(rig.line->turn());
    rig.key('a');
    rig.key('b');
    held->giveUp();
    TEST_CHECK(rig.dropped == 2 && !held->valid() && rig.line->idle());
    held->giveUp(); // counts no more
    rig.key('c');
    TEST_CHECK(rig.done == "c" && rig.dropped == 2);
    // The end of one that was given up is not that of the one after it.
    const auto next = rig.line->turn();
    rig.key('d');
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done == "c" && next.valid());

    // Nobody of the editor's has the keyboard when it is time.
    Rig other;
    other.focused = false;
    held = other.line->turn();
    other.key('a');
    other.key('b');
    held.reset();
    other.drain();
    TEST_CHECK(other.done == "--" && other.dropped == 2 && other.line->idle());
  }

  void waitsOnlySoLong() {
    Rig rig;
    const auto held = rig.line->turn();
    round();
    TEST_CHECK(!timerRuns()); // nothing waits for it
    rig.key('a');
    TEST_CHECK(timerRuns());
    const auto start = std::chrono::steady_clock::now();
    while (rig.dropped == 0 && std::chrono::steady_clock::now() - start < kPatience * 3) {
      round();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(std::chrono::steady_clock::now() - start >= kPatience);
    TEST_CHECK(rig.dropped == 1 && !held.valid() && rig.line->idle() && !timerRuns());

    // For each thing anew.
    Rig slow;
    auto one = std::optional(slow.line->turn());
    slow.line->run([&](Turn turn) { one = std::move(turn); });
    slow.key('a');
    std::this_thread::sleep_for(kPatience * 2 / 3);
    one.reset();
    slow.drain();
    TEST_CHECK(one && one->valid());
    std::this_thread::sleep_for(kPatience * 2 / 3);
    slow.drain();
    TEST_CHECK(slow.dropped == 0 && one->valid());
    one.reset();
    slow.drain();
    TEST_CHECK(slow.done == "a" && slow.dropped == 0);
  }

  void goesAtAnyTime() {
    Rig rig;
    auto held = std::optional(rig.line->turn());
    rig.key('a');
    held.reset();
    held = rig.line->turn();
    rig.line.reset(); // with a turn, a key and a round of the main loop to come
    TEST_CHECK(!held->valid() && !timerRuns());
    held->giveUp();
    held.reset();
    rig.drain();
    TEST_CHECK(rig.done.empty() && rig.dropped == 0);
    // In the middle of a key.
    Rig ends;
    held = ends.line->turn();
    ends.line->onKey = [&](const EditorLine::Key&) {
      ends.line.reset();
      return false;
    };
    ends.key('a');
    held.reset();
    ends.drain();
    TEST_CHECK(!ends.line && ends.dropped == 0);
  }

  // Who waits for the keys to be done hears of it, once, and after the last of them.
  void saysWhenTheLastIsDone() {
    Rig rig;
    std::vector<std::string> heard;
    rig.line->onEmptied = [&] { heard.push_back(rig.done); };
    std::optional<Turn> held;
    rig.line->run([&](Turn turn) { held = std::move(turn); });
    TEST_CHECK(heard.empty()); // nothing waited
    rig.key('a');
    rig.key('b');
    held.reset();
    rig.drain();
    TEST_CHECK(heard == std::vector<std::string>{"ab"});
  }
} // namespace

int main() {
  doesAtOnceWhileNothingWaits();
  keepsTheOrder();
  givesUp();
  waitsOnlySoLong();
  goesAtAnyTime();
  saysWhenTheLastIsDone();
  return 0;
}
