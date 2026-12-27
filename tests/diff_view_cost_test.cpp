#include "cpu_budget.h"
#include "diff_view_rig.h"

#include <fstream>
#include <malloc.h>
#include <sys/resource.h>

// What a view of changes over a file of 1 MB costs: the time from the two texts to its first whole picture, the time
// a frame takes while it scrolls, memory here, and processor time while nothing happens.
using namespace luciole::test::diff;

namespace {
  using Clock = std::chrono::steady_clock;

  double milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

  double processorTime() {
    rusage used{};
    (void)::getrusage(RUSAGE_SELF, &used);
    const auto of = [](const timeval& time) {
      return static_cast<double>(time.tv_sec) + (static_cast<double>(time.tv_usec) / 1e6);
    };
    return of(used.ru_utime) + of(used.ru_stime);
  }

  // Kilobytes only one process holds, this one if none is named.
  std::size_t memory(const std::string& process = "self") {
    Pump::pump();
    (void)::malloc_trim(0);
    std::ifstream in("/proc/" + process + "/smaps_rollup");
    std::size_t out = 0;
    for (std::string line; std::getline(in, line);) {
      if (line.starts_with("Private_")) {
        out += std::stoul(line.substr(line.find_first_of("0123456789")));
      }
    }
    return out;
  }

  std::string source(std::size_t size, bool changed) {
    std::string text;
    for (int i = 0; text.size() < size; ++i) {
      text += std::format(
          "    let value_{} = compute(\"{}\", {}); // a remark about it\n", i, i, changed && i % 50 == 0 ? i : i * 7
      );
    }
    return text;
  }

  void opensAndScrolls(::test::SceneCapture& capture) {
    constexpr std::size_t kSize = 1'000'000;
    {
      Rig first(capture, source(1000, false), source(1000, true), "a.rs"); // fonts and programs are loaded once
      (void)first.settle();
    }
    const auto before = memory();
    auto older = source(kSize, false);
    auto newer = source(kSize, true);
    const auto start = Clock::now();
    Rig rig(capture, std::move(older), std::move(newer), "a.rs");
    rig.width = 1000;
    rig.height = 800;
    double compared = 0;
    double drawing = 0; // by the software that stands in for a graphics card here
    std::size_t drawn = 0;
    const auto draw = [&] {
      const auto from = Clock::now();
      (void)capture.capture(*rig.view, rig.width, rig.height, 1);
      drawing += milliseconds(Clock::now() - from);
    };
    draw();
    while (!rig.view->settled()) {
      TEST_CHECK(Clock::now() - start < std::chrono::seconds(40));
      g_main_context_iteration(nullptr, drawn == rig.framesAsked ? TRUE : FALSE); // a frame asked for is due now
      Pump::pump();
      if (rig.comparisons > 0 && compared == 0) {
        compared = milliseconds(Clock::now() - start);
      }
      if (drawn != rig.framesAsked) {
        drawn = rig.framesAsked; // before the frame, which may ask for the next one
        rig.view->update();
        draw();
      }
    }
    const auto opened = milliseconds(Clock::now() - start) - drawing;
    TEST_CHECK(::test::withinBudget(opened, 50, "milliseconds to open 1 MB"));
    std::println("{:.1f} ms until the changes were known, {:.1f} ms of drawing left out", compared, drawing);
    TEST_CHECK(rig.view->summary()->changes > 200);
    std::println("{} kB in the engine", memory(std::to_string(rig.engine->pid())));
    std::println("{} kB before, {} kB with the view, {} lines held", before, memory(), rig.view->linesHeld());

    double worst = 0;
    double sum = 0;
    constexpr int kFrames = 200;
    for (int i = 0; i < kFrames; ++i) {
      rig.view->scrollTo(0, rig.view->maxScrollY() * i / kFrames);
      Pump::pump();
      const auto from = Clock::now();
      rig.view->update();
      const auto took = milliseconds(Clock::now() - from);
      (void)capture.capture(*rig.view, rig.width, rig.height, 1);
      worst = std::max(worst, took);
      sum += took;
    }
    std::println("{:.3f} ms for a frame on average", sum / kFrames);
    TEST_CHECK(::test::withinBudget(worst, 3, "milliseconds for the slowest frame"));
    (void)rig.settle();

    const auto idleFrom = processorTime();
    for (int i = 0; i < 100; ++i) {
      Pump::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::println("{:.4f} s of processor time in a second of rest", processorTime() - idleFrom);
  }
} // namespace

int main() {
  if (!program()) {
    return 0;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  opensAndScrolls(*capture);
  return 0;
}
