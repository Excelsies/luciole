#include "cpu_budget.h"
#include "incant/engine.h"
#include "incant/engine_path.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace incant = luciole::incant;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {
  // The processor time of this thread, in milliseconds.
  double processorTime() {
    timespec now{};
    TEST_CHECK(::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) == 0);
    return (static_cast<double>(now.tv_sec) * 1e3) + (static_cast<double>(now.tv_nsec) / 1e6);
  }

  // The longest single turn of the main loop: by the clock, and the most processor time one took.
  struct Longest {
    milliseconds clock{};
    double processor = 0;
  };

  // Turns the main loop until `done`, for at most twenty seconds.
  Longest until(const std::function<bool()>& done, std::source_location caller = std::source_location::current()) {
    const auto start = Clock::now();
    Clock::duration longest{};
    double processor = 0;
    while (!done() && Clock::now() - start < std::chrono::seconds(20)) {
      const auto turn = Clock::now();
      const double before = processorTime();
      const bool worked = g_main_context_iteration(nullptr, FALSE) != FALSE;
      processor = std::max(processor, processorTime() - before);
      longest = std::max(longest, Clock::now() - turn);
      if (!worked) {
        std::this_thread::sleep_for(milliseconds(1));
      }
    }
    luciole::test::check(done(), "the wait finished", caller);
    return {.clock = std::chrono::duration_cast<milliseconds>(longest), .processor = processor};
  }

  bool running(int pid) { return ::kill(pid, 0) == 0 || errno != ESRCH; }

  std::string frame(std::string_view body) {
    std::string out;
    for (unsigned shift = 0; shift < 32; shift += 8) {
      out += static_cast<char>(body.size() >> shift & 255U);
    }
    return out.append(body);
  }

  // The answer "done" to request 1, and rows for document 1 nobody asked for.
  const std::string kDone = frame(std::string_view("\1\0\0\0\5", 5));
  const std::string kRows = frame(
      std::string_view(
          "\0\0\0\0\2"
          "\1\0\0\0"
          "\1\0\0\0"
          "\0"
          "\1\0\0\0\0\0\0\0\0\0\0\0"
          "\0\0\0\0\0\0\0\0"
          "\0\0\0\0"
          "\0\0\0\0",
          42
      )
  );

  // An engine whose output is fixed: a shell script that plays `script` in a folder holding the file `reply`.
  struct Fake {
    luciole::test::TempFolder folder{"luciole-incant-test"};
    fs::path program = folder.path() / "engine";

    Fake(std::string_view reply, std::string_view script) {
      std::ofstream(folder.path() / "reply", std::ios::binary) << reply;
      std::ofstream(program) << "#!/bin/sh\ncd '" << folder.path().native() << "'\n" << script << "\n";
      fs::permissions(program, fs::perms::owner_all);
    }
  };

  struct Heard {
    std::optional<incant::Reply> answer;
    int rows = 0;
    int stops = 0;
  };

  std::unique_ptr<incant::Document> listen(const std::shared_ptr<incant::Engine>& engine, Heard& heard) {
    auto document = std::make_unique<incant::Document>(engine);
    document->onRows = [&heard](const incant::Rows&) { ++heard.rows; };
    document->onStopped = [&heard] {
      TEST_CHECK(heard.answer.has_value()); // what was asked is answered first
      ++heard.stops;
    };
    document->send(incant::request::save(), [&heard](incant::Reply reply) { heard.answer = std::move(reply); });
    TEST_CHECK(!heard.answer); // never from inside the call
    return document;
  }

  void readsFramesInPieces() {
    const Fake fake(
        kDone + kRows,
        "case \"$GLIBC_TUNABLES\" in *arena_max=1) ;; *) exit 3 ;; esac\n"
        "for i in 1 2 3 4 5 6 7 8 9; do dd bs=1 count=1 2>/dev/null; sleep 0.01; done <reply\n"
        "tail -c +10 reply; cat >/dev/null" // the shell keeps its output open
    );
    const auto* const given = g_getenv("GLIBC_TUNABLES");
    const std::string tunables = given != nullptr ? given : "none";
    Heard heard;
    auto engine = incant::Engine::start(fake.program).value();
    const auto document = listen(engine, heard);
    until([&] { return heard.rows == 1; });
    TEST_CHECK(std::holds_alternative<incant::Done>(*heard.answer));
    TEST_CHECK(heard.stops == 0 && !engine->stopped());
    const auto* const left = g_getenv("GLIBC_TUNABLES");
    TEST_CHECK(tunables == (left != nullptr ? left : "none")); // set for the engine only
  }

  // Answers find their requests by number, in whatever order they come.
  void takesAnswersInAnyOrder() {
    const std::string failed = frame(std::string_view("\1\0\0\0\0\4\0\0\0late\3", 14));
    const Fake fake(
        frame(std::string_view("\2\0\0\0\5", 5)) + failed, "dd bs=1 count=1 >/dev/null 2>&1; cat reply; cat >/dev/null"
    );
    auto engine = incant::Engine::start(fake.program).value();
    incant::Document document(engine);
    std::string order;
    document.send(incant::request::follow(0), [&](const incant::Reply& reply) {
      const auto& failure = std::get<incant::Failure>(reply);
      order += failure.reason == incant::FailureReason::Superseded ? failure.message : "wrong reason";
    });
    document.send(incant::request::save(), [&](const incant::Reply& reply) {
      order += std::holds_alternative<incant::Done>(reply) ? "done " : "";
    });
    until([&] { return order.contains("late") || order.contains("wrong"); });
    TEST_CHECK(order == "done late" && !engine->stopped());
  }

  // Every way an engine can fail: the request is answered with a failure, the document is told once, and a request
  // sent afterwards fails as well.
  void stopsWithAReason(std::string_view reply, std::string_view script, std::string_view reason, int patience = 15) {
    const Fake fake(reply, script);
    Heard heard;
    auto engine = incant::Engine::start(fake.program, std::chrono::seconds(patience)).value();
    const int pid = engine->pid();
    const auto document = listen(engine, heard);
    const auto longest = until([&] { return heard.stops == 1; });
    TEST_CHECK(longest.clock < milliseconds(200));
    if (!engine->reason().contains(reason)) {
      std::println("expected '{}', got '{}'", reason, engine->reason());
    }
    TEST_CHECK(engine->stopped() && document->stopped() && engine->reason().contains(reason));
    TEST_CHECK(std::get<incant::Failure>(*heard.answer).reason == incant::FailureReason::Stopped);
    std::optional<incant::Reply> late;
    document->send(incant::request::undo(), [&](incant::Reply answer) { late = std::move(answer); });
    TEST_CHECK(!late);
    until([&] { return late.has_value(); });
    TEST_CHECK(std::get<incant::Failure>(*late).reason == incant::FailureReason::Stopped && heard.stops == 1);
    until([&] { return !running(pid); });
  }

  void failures() {
    stopsWithAReason("", "exit 3", "the process ended");
    stopsWithAReason(kDone.substr(0, 6), "cat reply", "the process ended");
    stopsWithAReason(frame("\1"), "cat reply; exec cat >/dev/null", "malformed frame");
    stopsWithAReason(frame({"\1\0\0\0\1\xFF\xFF\xFF\xFF", 9}), "cat reply; exec cat >/dev/null", "malformed frame");
    stopsWithAReason("\xFF\xFF\xFF\x7F", "cat reply; exec cat >/dev/null", "a frame of 2147483647 bytes");
    stopsWithAReason(frame({"\2\0\0\0\5", 5}), "cat reply; exec cat >/dev/null", "request 2, which was not asked");
    // One that hangs, ignores that its input closes, and has to be killed.
    stopsWithAReason("", "trap '' TERM; exec sleep 60", "no answer for 1 seconds", 1);
    const auto missing = incant::Engine::start("/nonexistent/incant-engine");
    TEST_CHECK(!missing && missing.error().contains("/nonexistent/incant-engine"));
  }

  // An engine that reads nothing: a send of far more than a pipe holds returns and the rest waits, without work.
  // It has to be killed once nobody holds it.
  void neverWaitsForAFullPipe() {
    const Fake fake("", "exec sleep 60");
    auto engine = incant::Engine::start(fake.program).value();
    const int pid = engine->pid();
    {
      incant::Document document(engine);
      auto request = incant::request::open("big", std::string(std::size_t{64} << 20U, 'x'));
      document.send(std::move(request), nullptr);
      const auto left = engine->queued();
      TEST_CHECK(left > std::size_t{60} << 20U);
      for (int i = 0; i < 100; ++i) {
        TEST_CHECK(g_main_context_iteration(nullptr, FALSE) == FALSE);
      }
      TEST_CHECK(engine->queued() == left);
    }
    engine.reset();
    until([&] { return !running(pid); });
  }

  // However much waits, a turn of the loop moves no more than the limit in either direction.
  void movesLittleInOneTurn() {
    constexpr int kFrames = 40;
    constexpr int kFramesInOneTurn = 4;
    const std::size_t limit = kFramesInOneTurn * kRows.size();
    std::string reply = kDone;
    for (int i = 0; i < kFrames; ++i) {
      reply += kRows;
    }
    const Fake fake(reply, "cat reply; touch written; cat >/dev/null"); // the pipe holds all of the reply
    Heard heard;
    auto engine = incant::Engine::start(fake.program, incant::Engine::kPatience, limit).value();
    const int pid = engine->pid();
    auto document = listen(engine, heard);
    document->send(incant::request::open("big", std::string(kFrames * limit, 'x')), nullptr);
    TEST_CHECK(engine->queued() >= (kFrames - 1) * limit);
    for (int i = 0; i < 20'000 && !fs::exists(fake.folder.path() / "written"); ++i) {
      std::this_thread::sleep_for(milliseconds(1)); // without a turn of the loop
    }
    TEST_CHECK(fs::exists(fake.folder.path() / "written"));
    int mostFrames = 0;
    std::size_t mostSent = 0;
    for (int i = 0; i < 20'000 && (heard.rows < kFrames || engine->queued() > 0); ++i) {
      const int rows = heard.rows;
      const auto queued = engine->queued();
      if (g_main_context_iteration(nullptr, FALSE) == FALSE) {
        std::this_thread::sleep_for(milliseconds(1));
      }
      mostFrames = std::max(mostFrames, heard.rows - rows);
      mostSent = std::max(mostSent, queued - engine->queued());
    }
    TEST_CHECK(heard.rows == kFrames && engine->queued() == 0);
    TEST_CHECK(mostFrames == kFramesInOneTurn);
    TEST_CHECK(mostSent == limit);
    document.reset();
    engine.reset();
    until([&] { return !running(pid); });
  }

  void findsTheProgram() {
    const luciole::test::TempFolder folder("luciole-incant-path");
    const auto make = [&](const char* name, fs::perms perms) {
      fs::create_directories((folder.path() / name).parent_path());
      std::ofstream(folder.path() / name) << "x";
      fs::permissions(folder.path() / name, perms);
      return folder.path() / name;
    };
    incant::EnginePlaces places{.chosen = {}, .beside = folder.path() / "bin", .libexec = folder.path() / "libexec"};
    TEST_CHECK(!incant::findEngine(places));
    const auto installed = make("libexec/incant-engine", fs::perms::owner_all);
    TEST_CHECK(incant::findEngine(places) == installed);
    (void)make("bin/incant-engine", fs::perms::owner_read); // not a program: passed over
    TEST_CHECK(incant::findEngine(places) == installed);
    const auto beside = make("bin/incant-engine", fs::perms::owner_all);
    TEST_CHECK(incant::findEngine(places) == beside);
    places.chosen = (folder.path() / "other").native();
    const auto wrong = incant::findEngine(places);
    TEST_CHECK(!wrong && wrong.error().contains(places.chosen));
    places.chosen = installed.native();
    TEST_CHECK(incant::findEngine(places) == installed);
    const auto own = incant::EnginePlaces::fromProcess();
    TEST_CHECK(own.beside == fs::read_symlink("/proc/self/exe").parent_path() && own.libexec.is_absolute());
  }

  template <typename T> T ask(incant::Document& document, incant::Request request) {
    std::optional<incant::Reply> answer;
    document.send(std::move(request), [&](incant::Reply reply) { answer = std::move(reply); });
    until([&] { return answer.has_value(); });
    if (const auto* failure = std::get_if<incant::Failure>(&*answer)) {
      std::println("the engine answered: {}", failure->message);
    }
    TEST_CHECK(std::holds_alternative<T>(*answer));
    return std::get<T>(std::move(*answer));
  }

  // Gives the engine's process number; nothing holds the engine any more.
  int withTheRealEngine(const fs::path& program) {
    namespace rq = incant::request;
    auto engine = incant::Engine::shared(program).value();
    TEST_CHECK(incant::Engine::shared(program).value() == engine);
    const int pid = engine->pid();
    auto first = std::make_unique<incant::Document>(engine);
    auto second = std::make_unique<incant::Document>(engine);
    const auto opened = ask<incant::Opened>(*first, rq::open("a.rs", "fn main() {\r\n    go();\r\n}\r\n"));
    TEST_CHECK(opened.language == "Rust" && opened.crlf);
    (void)ask<incant::Opened>(*second, rq::open("b.txt", "other"));
    auto rows = ask<incant::Rows>(*first, rq::view(0, 10));
    TEST_CHECK(rows.lineCount == 4 && rows.rows.size() == 4 && rows.rows[1].text == "    go();" && !rows.modified);
    rows = ask<incant::Rows>(*first, rq::pick(0, incant::PickUnit::Word, false));
    TEST_CHECK((rows.selections == std::vector{incant::Selection{.anchor = 0, .head = 2}}));
    TEST_CHECK(ask<incant::Copied>(*first, rq::copy()).text == "fn");
    rows = ask<incant::Rows>(*first, rq::insert("pub fn"));
    TEST_CHECK(rows.modified && rows.rows[0].text == "pub fn main() {" && rows.caretColumn == 6);
    const auto content = ask<incant::Content>(*first, rq::save());
    TEST_CHECK(content.bytes == "pub fn main() {\r\n    go();\r\n}\r\n");
    (void)ask<incant::Done>(*first, rq::saved(content.save));
    TEST_CHECK(!ask<incant::Rows>(*first, rq::view(0, 10)).modified);
    // With every answer in, the main loop has nothing to wait for: no clock runs.
    int wait = 0;
    TEST_CHECK(g_main_context_prepare(nullptr, nullptr) == FALSE);
    (void)g_main_context_query(nullptr, G_MAXINT, &wait, nullptr, 0);
    TEST_CHECK(wait == -1);
    TEST_CHECK(ask<incant::Rows>(*second, rq::view(0, 10)).rows[0].text == "other");
    const auto refused = ask<incant::Failure>(*second, incant::Request{});
    TEST_CHECK(!refused.message.empty() && refused.reason == incant::FailureReason::Refused && !engine->stopped());

    // A request over what a frame may hold is refused, where the engine itself would end, and every text with it.
    (void)ask<incant::Failure>(*second, rq::insert(std::string(std::size_t{258} << 20U, 'x')));
    TEST_CHECK(!engine->stopped() && ask<incant::Rows>(*second, rq::view(0, 10)).rows[0].text == "other");

    // A large text goes both ways without one long turn of the loop.
    std::string text;
    while (text.size() < std::size_t{24} << 20U) {
      text += "a line of plain text that is repeated many times over\n";
    }
    incant::Document large(engine);
    std::optional<incant::Reply> back;
    const auto start = Clock::now();
    const double before = processorTime();
    large.send(rq::open("big.txt", text), nullptr);
    large.send(rq::save(), [&](incant::Reply reply) { back = std::move(reply); });
    const double sent = processorTime() - before;
    const auto longest = until([&] { return back.has_value(); });
    std::println(
        "{} MB there and back: {} ms, longest turn {} ms", text.size() >> 20U,
        std::chrono::duration_cast<milliseconds>(Clock::now() - start).count(), longest.clock.count()
    );
    TEST_CHECK(std::get<incant::Content>(*back).bytes == text);
    TEST_CHECK(test::withinGuard(longest.processor, 100, "processor time of the longest turn, ms"));
    TEST_CHECK(test::withinGuard(sent, 100, "processor time of both sends, ms"));

    // Both directions full at once: the engine takes no request while an answer waits, and answers are read while
    // requests wait.
    int answers = 0;
    for (int i = 0; i < 3; ++i) {
      large.send(rq::save(), [&](const incant::Reply&) { ++answers; });
      large.send(rq::insert(text.substr(0, std::size_t{4} << 20U)), [&](const incant::Reply&) { ++answers; });
    }
    until([&] { return answers == 6; });

    // An answer owed to a document that is gone is dropped.
    first->send(rq::undo(), [](const incant::Reply&) { TEST_CHECK(false); });
    first.reset();
    (void)ask<incant::Rows>(*second, rq::view(0, 1));
    TEST_CHECK(running(pid));
    std::weak_ptr<incant::Engine> gone = engine;
    engine.reset();
    TEST_CHECK(!gone.expired());
    second.reset();
    return pid;
  }

  // An engine that is busy, so that it does not see its input close, is gone at once when the process that started it
  // is killed.
  void endsWithAKilledProcess() {
    const Fake busy({}, "exec sleep 60");
    std::array<int, 2> told{};
    TEST_CHECK(::prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 && ::pipe(told.data()) == 0); // its orphan comes to this process
    const auto owner = ::fork();
    if (owner == 0) {
      const auto engine = incant::Engine::start(busy.program);
      const int pid = engine ? (*engine)->pid() : 0;
      (void)!::write(told[1], &pid, sizeof pid);
      ::pause();
      ::_exit(0);
    }
    int engine = 0;
    TEST_CHECK(::read(told[0], &engine, sizeof engine) == sizeof engine && engine > 0 && running(engine));
    ::close(told[0]);
    ::close(told[1]);
    const auto start = Clock::now();
    int status = 0;
    TEST_CHECK(::kill(owner, SIGKILL) == 0 && ::waitpid(owner, &status, 0) == owner);
    const bool gone = ::waitpid(engine, &status, 0) == engine;
    TEST_CHECK(gone && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    TEST_CHECK(Clock::now() - start < std::chrono::seconds(5));
    TEST_CHECK(::prctl(PR_SET_CHILD_SUBREAPER, 0) == 0);
  }
} // namespace

int main() {
  readsFramesInPieces();
  takesAnswersInAnyOrder();
  failures();
  endsWithAKilledProcess();
  neverWaitsForAFullPipe();
  movesLittleInOneTurn();
  findsTheProgram();
  const auto program = incant::findEngine(incant::EnginePlaces::fromProcess());
  if (!program) {
    std::println("not run against the real engine: {}", program.error());
    return 0;
  }
  const int pid = withTheRealEngine(*program);
  until([&] { return !running(pid); });
  std::println("run against {}", program->native());
  return 0;
}
