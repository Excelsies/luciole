#include "cpu_budget.h"
#include "engine_editor_rig.h"
#include "ui/controls/markdown_view.h"

#include <fstream>
#include <malloc.h>

// What the formatted view of a Markdown file of 5 MB costs: the time to its first picture, a frame while it scrolls,
// and memory here and in the engine.
using namespace luciole::test::engine;

namespace {
  using Clock = std::chrono::steady_clock;

  double milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

  // Kilobytes only one process holds, this one if none is named.
  std::size_t memory(const std::string& process = "self") {
    Rig::pump();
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

  std::string document(std::size_t size) {
    std::string text;
    for (int i = 0; text.size() < size; ++i) {
      text += std::format(
          "## Part {0}\n\nA paragraph with **strong** and *slanted* words, `code` and a "
          "[link](https://example.org/{0}) "
          "that goes on for more than one line of the view, as most of them do.\n\n- one\n- [x] two\n  1. three\n\n"
          "> A quote\n\n```rust\nfn part_{0}() -> u32 {{\n    {0} // a remark\n}}\n```\n\n"
          "| Name | Count |\n|:-----|------:|\n| part | {0} |\n| other | 2 |\n\n",
          i
      );
    }
    return text;
  }

  void opensAndScrolls(::test::SceneCapture& capture) {
    {
      Rig first(capture, document(2000), "a.md"); // fonts and programs are loaded once
      first.settle();
      MarkdownView view(*first.text, 0);
      while (!view.settled()) {
        Rig::pump();
        view.update();
        (void)capture.capture(view, 1000, 800, 1);
      }
    }
    Rig rig(capture, document(5'000'000), "a.md");
    rig.settle();
    const auto engine =
        std::to_string(luciole::incant::Engine::shared(program().value()).value()->pid()); // the one the text is in;
    const auto here = memory();
    const auto there = memory(engine);

    MarkdownView view(*rig.text, 0);
    rig.dispatcher.setSceneRoot(&view);
    // The time of a frame up to its drawing, which is done by the software that stands in for a graphics card here.
    const auto frame = [&] {
      const auto from = Clock::now();
      Rig::pump();
      view.update();
      view.arrange(capture.renderer(), {.x = 0, .y = 0, .width = 1000, .height = 800});
      const auto took = milliseconds(Clock::now() - from);
      (void)capture.capture(view, 1000, 800, 1);
      return took;
    };
    const auto settle = [&] {
      double spent = 0;
      const auto deadline = Clock::now() + std::chrono::seconds(40);
      do {
        TEST_CHECK(Clock::now() < deadline);
        spent += frame();
      } while (!view.settled());
      return spent;
    };
    const auto asked = Clock::now();
    const double first = settle();
    std::println("{:.1f} ms until it was shown, drawing and all", milliseconds(Clock::now() - asked));
    TEST_CHECK(::test::withinBudget(first, 60, "milliseconds to show it"));
    std::println("{} kB more here, {} kB more in the engine", memory() - here, memory(engine) - there);

    double worst = 0;
    double sum = 0;
    constexpr int kFrames = 300;
    for (int i = 0; i < kFrames; ++i) {
      view.scrollBy(120);
      const double took = frame();
      worst = std::max(worst, took);
      sum += took;
    }
    std::println("{:.3f} ms for a frame on average", sum / kFrames);
    TEST_CHECK(::test::withinBudget(worst, 16, "milliseconds for the slowest frame"));
    view.scrollToLine(rig.text->rows().lineCount / 2);
    TEST_CHECK(::test::withinBudget(settle(), 60, "milliseconds to go to the middle"));
    TEST_CHECK(view.itemCount() < 1000 && view.shownNodes() < 200);
    std::println("{} kB more here, {} kB more in the engine", memory() - here, memory(engine) - there);
    rig.dispatcher.setSceneRoot(nullptr);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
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
