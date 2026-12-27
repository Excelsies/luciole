#include "core/deferred_call.h"
#include "incant/engine_path.h"
#include "incant/pattern_search.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <thread>
#include <utility>
#include <variant>

// A search for a pattern in an engine of its own: what it finds, what it says when it finds nothing out, and that its
// engine is gone as soon as it is.
namespace {
  namespace incant = luciole::incant;
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using std::chrono::milliseconds;

  void until(const std::function<bool()>& done, std::source_location caller = std::source_location::current()) {
    const auto start = Clock::now();
    while (!done() && Clock::now() - start < std::chrono::seconds(20)) {
      if (g_main_context_iteration(nullptr, FALSE) == FALSE) {
        std::this_thread::sleep_for(milliseconds(1));
      }
      for (auto& call : DeferredCall::takePending()) {
        call();
      }
    }
    luciole::test::check(done(), "the wait finished", caller);
  }

  bool running(int pid) { return ::kill(pid, 0) == 0 || errno != ESRCH; }

  struct Searched {
    std::unique_ptr<incant::PatternSearch> search;
    std::optional<incant::Reply> reply;
    int pid = 0;

    Searched(const fs::path& program, const char* text, const char* pattern) {
      search = std::make_unique<incant::PatternSearch>(
          program, text, pattern, incant::FindOptions{.matchCase = true, .wholeWords = false, .pattern = true},
          [this](incant::Reply given) {
            search.reset(); // as its holder does
            reply = std::move(given);
          }
      );
      pid = search->pid();
      TEST_CHECK(!reply); // never from inside the call
    }
    const incant::Reply& answer() {
      until([&] { return reply.has_value(); });
      return *reply;
    }
  };

  void finds(const fs::path& engine) {
    // The places are those of the text the copy was taken of: after its byte order mark, line breaks counted whole.
    Searched found(
        engine,
        "\xEF\xBB\xBF"
        "a1\r\nb2\r\n",
        "\\d"
    );
    TEST_CHECK(found.pid > 0);
    const auto& places = std::get<incant::Places>(found.answer()).places;
    TEST_CHECK(places.size() == 2 && places[0].start == 1 && places[0].end == 2 && places[1].start == 5);
    until([&] { return !running(found.pid); });
    Searched wrong(engine, "text", "(");
    const auto& failure = std::get<incant::Failure>(wrong.answer());
    TEST_CHECK(failure.reason == incant::FailureReason::Refused && failure.message.starts_with("the pattern is wrong"));
  }

  // An engine that takes everything and answers nothing, and does not end with its input.
  void givesUp() {
    const luciole::test::TempFolder folder{"luciole-pattern-test"};
    const auto hung = folder.path() / "engine";
    std::ofstream(hung) << "#!/bin/sh\nexec sleep 60\n";
    fs::permissions(hung, fs::perms::owner_all);
    const auto start = Clock::now();
    Searched slow(hung, "text", "t");
    const auto& failure = std::get<incant::Failure>(slow.answer());
    TEST_CHECK(failure.reason == incant::FailureReason::Stopped);
    const auto took = Clock::now() - start;
    TEST_CHECK(took >= incant::PatternSearch::kPatience && took < std::chrono::seconds(8));
    const auto gone = Clock::now();
    until([&] { return !running(slow.pid); });
    TEST_CHECK(Clock::now() - gone < std::chrono::seconds(1));

    // Nobody waits for one that was dropped.
    Searched dropped(hung, "text", "t");
    TEST_CHECK(running(dropped.pid));
    const auto end = Clock::now();
    dropped.search.reset();
    until([&] { return !running(dropped.pid); });
    TEST_CHECK(Clock::now() - end < std::chrono::seconds(1) && !dropped.reply);
  }

  void saysWhenThereIsNoEngine() {
    Searched none("/nowhere/incant-engine", "text", "t");
    TEST_CHECK(none.pid == 0);
    TEST_CHECK(std::get<incant::Failure>(none.answer()).reason == incant::FailureReason::Stopped);
    const Searched broken("/bin/false", "text", "t");
    until([&] { return broken.reply.has_value(); });
    TEST_CHECK(std::get<incant::Failure>(*broken.reply).reason == incant::FailureReason::Stopped);
  }
} // namespace

int main() {
  const auto engine = incant::findEngine(incant::EnginePlaces::fromProcess());
  if (!engine) {
    std::println("skipped, as there is no text engine: {}", engine.error());
    return 77;
  }
  finds(*engine);
  givesUp();
  saysWhenThereIsNoEngine();
  return 0;
}
